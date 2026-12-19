// SPDX-License-Identifier: Apache-2.0
//! Values sealed before they go into the flash: a network's password, a key.
//!
//! The key is made from what only this board has, its unique id, and a label that says whose settings they are.
//! A copy of the flash then shows no readable secret, and means nothing in another board or to another firmware
//! that uses another label. A sealed value that was changed, or moved under another name, is refused.
//!
//! This is not a safe: a chip without a place for keys gives its unique id to whoever holds the board, and they can
//! make the same key. What it keeps a secret from is a flash dump that has left the board.
//!
//! The sealing is XChaCha20-Poly1305 of the RustCrypto project
//! ([chacha20poly1305](https://crates.io/crates/chacha20poly1305)), with a new random nonce for every value stored.

use chacha20poly1305::{AeadInOut, KeyInit, Tag, XChaCha20Poly1305, XNonce};
use craftcore::Sha256;
use embedded_storage::nor_flash::NorFlash;

use crate::{fault, key, Fault, Store, NAME};

/// The bytes a sealed value takes over its own length: a format byte, the nonce and the tag.
pub const SEALED: usize = 1 + NONCE + TAG;

const NONCE: usize = 24;
const TAG: usize = 16;
/// The first byte of a sealed value: the way it is sealed, should that ever change
const FORMAT: u8 = 1;

/// Where bytes no one can guess come from: the chip's random number generator.
pub trait Random {
    /// Fills `bytes`, or says `false`: then nothing is sealed.
    async fn fill(&mut self, bytes: &mut [u8]) -> bool;
}

/// What seals and opens the values of one board and one label.
pub struct Seal<R> {
    cipher: XChaCha20Poly1305,
    random: R,
}

impl<R: Random> Seal<R> {
    /// `unique` is the board's own id, `label` whose settings they are: the device's name and what is kept
    /// ("hello wifi"). The same two give the same seal after every restart.
    pub fn new(unique: &[u8], label: &str, random: R) -> Self {
        Self { cipher: XChaCha20Poly1305::new(&derive(unique, label).into()), random }
    }
}

/// SHA-256 of the label's length (four bytes, the low one first), the label and the id.
fn derive(unique: &[u8], label: &str) -> [u8; 32] {
    let mut hash = Sha256::new();
    hash.update(&(label.len() as u32).to_le_bytes());
    hash.update(label.as_bytes());
    hash.update(unique);
    hash.finish()
}

impl<F: NorFlash, const N: usize> Store<F, N> {
    /// Stores a value sealed, in place of the one the name had. It takes [`SEALED`] bytes more than a plain one,
    /// so with 128 bytes of working room a sealed value is at most 71 bytes. An empty value is no value, as in
    /// [`Store::set`]. The same value as the name already has is not written again.
    pub async fn set_sealed<R: Random>(&mut self, seal: &mut Seal<R>, name: &str, value: &[u8]) -> Result<(), Fault> {
        let key = key(name)?;
        if value.is_empty() {
            return self.remove(name).await;
        }
        let len = value.len() + SEALED;
        if len > N.saturating_sub(NAME) {
            return Err(Fault::TooLong);
        }
        if matches!(self.get_sealed(seal, name).await, Ok(Some(kept)) if kept == value) {
            return Ok(());
        }
        let mut nonce = [0; NONCE];
        if !seal.random.fill(&mut nonce).await {
            return Err(Fault::Random);
        }
        let mut sealed = [0; N];
        sealed[0] = FORMAT;
        sealed[1..1 + NONCE].copy_from_slice(&nonce);
        let (text, tag) = sealed[1 + NONCE..len].split_at_mut(value.len());
        text.copy_from_slice(value);
        // the name is sealed along: the value opens under this name only
        let made = seal.cipher.encrypt_inout_detached(&XNonce::from(nonce), &key, text.into()).map_err(|_| Fault::TooLong)?;
        tag.copy_from_slice(&made);
        self.map.store_item(&mut self.room, &key, &&sealed[..len]).await.map_err(fault)
    }

    /// The value of a sealed setting, opened, or `None` if the name has none. [`Fault::Seal`] when what is stored
    /// does not open: sealed in another board or under another label, changed, or stored plain.
    pub async fn get_sealed<R>(&mut self, seal: &Seal<R>, name: &str) -> Result<Option<&[u8]>, Fault> {
        let key = key(name)?;
        // where in the working room the value lies, to open it there
        let room = self.room.as_ptr() as usize;
        let (at, len) = match self.map.fetch_item::<&[u8]>(&mut self.room, &key).await {
            Ok(Some(value)) if !value.is_empty() => (value.as_ptr() as usize - room, value.len()),
            Ok(_) => return Ok(None),
            Err(e) => return Err(fault(e)),
        };
        let sealed = self.room.get_mut(at..at + len).ok_or(Fault::Flash)?;
        if len <= SEALED || sealed[0] != FORMAT {
            return Err(Fault::Seal);
        }
        let (head, rest) = sealed.split_at_mut(1 + NONCE);
        let (text, tag) = rest.split_at_mut(len - SEALED);
        let nonce = XNonce::try_from(&head[1..]).map_err(|_| Fault::Seal)?;
        let tag = Tag::try_from(&*tag).map_err(|_| Fault::Seal)?;
        seal.cipher.decrypt_inout_detached(&nonce, &key, text.into(), &tag).map_err(|_| Fault::Seal)?;
        Ok(Some(&self.room[at + 1 + NONCE..at + len - TAG]))
    }

    /// A sealed text. `None` also when what is stored is not UTF-8.
    pub async fn get_sealed_str<R>(&mut self, seal: &Seal<R>, name: &str) -> Result<Option<&str>, Fault> {
        Ok(self.get_sealed(seal, name).await?.and_then(|v| core::str::from_utf8(v).ok()))
    }
}

#[cfg(test)]
mod tests {
    use super::derive;

    /// Against Python's hashlib: sha256(struct.pack("<I", 10) + b"hello wifi" + bytes(range(12))).hexdigest()
    #[test]
    fn key_as_python_makes_it() {
        let unique: [u8; 12] = core::array::from_fn(|i| i as u8);
        let hex = "a7a88aeb97846cd93cecf30c0b55416a5074aaf37687c5bdeef05d3f5a77edf6";
        let mut want = [0u8; 32];
        for (i, b) in want.iter_mut().enumerate() {
            *b = u8::from_str_radix(&hex[2 * i..2 * i + 2], 16).unwrap();
        }
        assert_eq!(derive(&unique, "hello wifi"), want);
    }
}
