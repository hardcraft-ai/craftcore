// SPDX-License-Identifier: Apache-2.0
//! Settings by name, kept in a few pages of a chip's flash: what a device remembers over a restart and over a
//! firmware update.
//!
//! The storing is [sequential-storage](sequential_storage)'s: every new value is written after the previous ones, a
//! page is erased only when it is full of values that have been replaced, and a power cut leaves either the old value
//! or the new one. This crate gives it names and craftcore's kind of flash, the blocking one of `embedded-storage`
//! that a chip's own flash has (for a stretch of it shared with a bootloader: `Part` of craftcore-boot).
//!
//! ```
//! # use craftcore_store::Store;
//! # async fn example<F: embedded_storage::nor_flash::NorFlash>(flash: F) -> Result<(), craftcore_store::Fault> {
//! let mut store: Store<_> = Store::new(flash)?;       // at least two erase units of flash
//! store.set_u32("blink", 200).await?;
//! assert_eq!(store.get_u32("blink").await?, Some(200));
//! store.set("ssid", b"workshop").await?;
//! store.remove("ssid").await?;
//! assert_eq!(store.get("ssid").await?, None);
//! # Ok(()) }
//! ```
#![no_std]
#![forbid(unsafe_code)]
// for one firmware's own types on its own executor: no promise that the futures are Send
#![allow(async_fn_in_trait)]

#[cfg(feature = "seal")]
mod seal;
#[cfg(feature = "seal")]
pub use seal::{Random, Seal, SEALED};

use embedded_storage::nor_flash::{ErrorType, NorFlash, ReadNorFlash};
use sequential_storage::cache::{Cache, Uncached};
use sequential_storage::map::{MapConfig, MapStorage};
use sequential_storage::Error;

/// The most bytes a name has.
pub const NAME: usize = 16;

type Key = [u8; NAME];

/// Why a setting was not read or stored.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Fault {
    /// The name is empty, longer than [`NAME`] bytes, or has a zero byte in it
    Name,
    /// The value is longer than this store takes
    TooLong,
    /// No room left, even after the pages were tidied
    Full,
    /// The area is less than two erase units, or not a whole number of them
    Area,
    /// The flash did not take it, or what is in it is no store and could not be mended: [`Store::erase`] starts over
    Flash,
    /// What is stored does not open: sealed in another board or under another label, changed, or not sealed at all
    Seal,
    /// No random bytes to seal with
    Random,
}

/// Settings in a flash of their own. `N` bytes of working room: a value is at most `N - 16` bytes, and `N` a
/// multiple of the flash's write size.
pub struct Store<F: NorFlash, const N: usize = 128> {
    map: MapStorage<Key, Now<F>, Cache<Uncached, Uncached, Uncached, Key>>,
    room: [u8; N],
}

impl<F: NorFlash, const N: usize> Store<F, N> {
    /// All of `flash` is the store's: at least two of its erase units.
    pub fn new(flash: F) -> Result<Self, Fault> {
        let config = MapConfig::try_new(0..flash.capacity() as u32).map_err(|_| Fault::Area)?;
        Ok(Self { map: MapStorage::new(Now(flash), config, Cache::new_uncached()), room: [0; N] })
    }

    /// The value of a setting, or `None` if it has none.
    pub async fn get(&mut self, name: &str) -> Result<Option<&[u8]>, Fault> {
        let key = key(name)?;
        match self.map.fetch_item::<&[u8]>(&mut self.room, &key).await {
            Ok(Some(value)) if !value.is_empty() => Ok(Some(value)),
            Ok(_) => Ok(None),
            Err(e) => Err(fault(e)),
        }
    }

    /// Stores a value, in place of the one the name had. An empty value is no value: the same as [`Store::remove`].
    pub async fn set(&mut self, name: &str, value: &[u8]) -> Result<(), Fault> {
        let key = key(name)?;
        if value.len() > N.saturating_sub(NAME) {
            return Err(Fault::TooLong);
        }
        self.map.store_item(&mut self.room, &key, &value).await.map_err(fault)
    }

    /// Forgets a setting. Nothing is written if it has no value.
    pub async fn remove(&mut self, name: &str) -> Result<(), Fault> {
        match self.get(name).await? {
            Some(_) => self.set(name, &[]).await,
            None => Ok(()),
        }
    }

    /// A number: four bytes, the low one first. `None` also when what is stored is not four bytes.
    pub async fn get_u32(&mut self, name: &str) -> Result<Option<u32>, Fault> {
        Ok(self.get(name).await?.and_then(|v| v.try_into().ok()).map(u32::from_le_bytes))
    }

    /// Stores a number, unless it is what the name already has: a setting written again and again wears no flash.
    pub async fn set_u32(&mut self, name: &str, value: u32) -> Result<(), Fault> {
        if self.get_u32(name).await? == Some(value) {
            return Ok(());
        }
        self.set(name, &value.to_le_bytes()).await
    }

    /// A text. `None` also when what is stored is not UTF-8.
    pub async fn get_str(&mut self, name: &str) -> Result<Option<&str>, Fault> {
        Ok(self.get(name).await?.and_then(|v| core::str::from_utf8(v).ok()))
    }

    /// Erases the whole store: every setting is gone.
    pub async fn erase(&mut self) -> Result<(), Fault> {
        self.map.erase_all().await.map_err(fault)
    }
}

fn key(name: &str) -> Result<Key, Fault> {
    let b = name.as_bytes();
    if b.is_empty() || b.len() > NAME || b.contains(&0) {
        return Err(Fault::Name);
    }
    let mut key = [0; NAME];
    key[..b.len()].copy_from_slice(b);
    Ok(key)
}

fn fault<E>(e: Error<E>) -> Fault {
    match e {
        Error::FullStorage => Fault::Full,
        Error::BufferTooBig | Error::BufferTooSmall(_) | Error::ItemTooBig | Error::SerializationError(_) => Fault::TooLong,
        _ => Fault::Flash,
    }
}

/// A flash that answers at once, for code that asks to wait: a chip's own flash blocks while it writes.
struct Now<F>(F);

impl<F: ErrorType> ErrorType for Now<F> {
    type Error = F::Error;
}

impl<F: ReadNorFlash> embedded_storage_async::nor_flash::ReadNorFlash for Now<F> {
    const READ_SIZE: usize = F::READ_SIZE;

    async fn read(&mut self, offset: u32, bytes: &mut [u8]) -> Result<(), Self::Error> {
        self.0.read(offset, bytes)
    }

    fn capacity(&self) -> usize {
        self.0.capacity()
    }
}

impl<F: NorFlash> embedded_storage_async::nor_flash::NorFlash for Now<F> {
    const WRITE_SIZE: usize = F::WRITE_SIZE;
    const ERASE_SIZE: usize = F::ERASE_SIZE;

    async fn erase(&mut self, from: u32, to: u32) -> Result<(), Self::Error> {
        self.0.erase(from, to)
    }

    async fn write(&mut self, offset: u32, bytes: &[u8]) -> Result<(), Self::Error> {
        self.0.write(offset, bytes)
    }
}
