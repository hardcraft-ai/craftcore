// SPDX-License-Identifier: Apache-2.0
//! Settings on a flash in memory that behaves as a chip's does.

use core::cell::RefCell;
use core::convert::Infallible;
use std::rc::Rc;

use craftcore_store::{Fault, Store};
use embedded_storage::nor_flash::{ErrorType, NorFlash, ReadNorFlash};

const PAGE: usize = 2048;

/// Pages of flash shared with the test, which looks into them and counts: writing only clears bits, in words of
/// eight bytes that are written once, and erasing is by the page
#[derive(Clone)]
struct Ram(Rc<RefCell<Inner>>);

struct Inner {
    bytes: Vec<u8>,
    erases: usize,
    writes: usize,
}

impl Ram {
    fn new(pages: usize) -> Self {
        Ram(Rc::new(RefCell::new(Inner { bytes: vec![0xff; pages * PAGE], erases: 0, writes: 0 })))
    }
}

impl ErrorType for Ram {
    type Error = Infallible;
}

impl ReadNorFlash for Ram {
    const READ_SIZE: usize = 1;
    fn read(&mut self, offset: u32, bytes: &mut [u8]) -> Result<(), Infallible> {
        bytes.copy_from_slice(&self.0.borrow().bytes[offset as usize..offset as usize + bytes.len()]);
        Ok(())
    }
    fn capacity(&self) -> usize {
        self.0.borrow().bytes.len()
    }
}

impl NorFlash for Ram {
    const WRITE_SIZE: usize = 8;
    const ERASE_SIZE: usize = PAGE;
    fn erase(&mut self, from: u32, to: u32) -> Result<(), Infallible> {
        assert!((from as usize).is_multiple_of(PAGE) && (to as usize).is_multiple_of(PAGE));
        let mut f = self.0.borrow_mut();
        f.bytes[from as usize..to as usize].fill(0xff);
        f.erases += (to - from) as usize / PAGE;
        Ok(())
    }
    fn write(&mut self, offset: u32, bytes: &[u8]) -> Result<(), Infallible> {
        assert!(offset.is_multiple_of(8) && bytes.len().is_multiple_of(8));
        let mut f = self.0.borrow_mut();
        f.writes += 1;
        for (i, word) in bytes.chunks(8).enumerate() {
            let at = offset as usize + i * 8;
            // as an STM32's flash has it: a word is written once after an erase; zeros may be written over it
            assert!(f.bytes[at..at + 8] == [0xff; 8] || word == [0; 8], "a word written twice at {at:#x}");
            f.bytes[at..at + 8].copy_from_slice(word);
        }
        Ok(())
    }
}

fn block_on<F: core::future::Future>(f: F) -> F::Output {
    let mut f = core::pin::pin!(f);
    let mut cx = core::task::Context::from_waker(core::task::Waker::noop());
    loop {
        if let core::task::Poll::Ready(v) = f.as_mut().poll(&mut cx) {
            return v;
        }
    }
}

#[test]
fn set_get_replace_and_remove() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        assert_eq!(store.get("blink").await, Ok(None));
        store.set_u32("blink", 200).await.unwrap();
        store.set("ssid", b"workshop").await.unwrap();
        assert_eq!(store.get_u32("blink").await, Ok(Some(200)));
        assert_eq!(store.get_str("ssid").await, Ok(Some("workshop")));
        store.set_u32("blink", 50).await.unwrap();
        assert_eq!(store.get_u32("blink").await, Ok(Some(50)));
        assert_eq!(store.get_u32("ssid").await, Ok(None), "eight bytes are no number");

        store.remove("ssid").await.unwrap();
        assert_eq!(store.get("ssid").await, Ok(None));
        store.set("ssid", b"attic").await.unwrap();
        assert_eq!(store.get("ssid").await.unwrap(), Some(&b"attic"[..]));

        // the same number again writes nothing, and neither does removing what is not there
        let writes = ram.0.borrow().writes;
        store.set_u32("blink", 50).await.unwrap();
        store.remove("never").await.unwrap();
        assert_eq!(ram.0.borrow().writes, writes);
    });
}

#[test]
fn what_is_stored_is_there_after_a_restart() {
    block_on(async {
        let ram = Ram::new(3);
        {
            let mut store: Store<_> = Store::new(ram.clone()).unwrap();
            store.set_u32("blink", 321).await.unwrap();
            store.set("name", "bench light".as_bytes()).await.unwrap();
        }
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        assert_eq!(store.get_u32("blink").await, Ok(Some(321)));
        assert_eq!(store.get_str("name").await, Ok(Some("bench light")));
        store.erase().await.unwrap();
        assert_eq!(store.get("blink").await, Ok(None));
        assert!(ram.0.borrow().bytes.iter().all(|&b| b == 0xff));
    });
}

#[test]
fn thousands_of_writes_in_three_pages() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        store.set("kept", b"all the way through").await.unwrap();
        for i in 0..5000u32 {
            store.set_u32("count", i).await.unwrap();
            if i % 7 == 0 {
                store.set("text", format!("value {i}").as_bytes()).await.unwrap();
            }
        }
        assert_eq!(store.get_u32("count").await, Ok(Some(4999)));
        assert_eq!(store.get_str("text").await, Ok(Some("value 4998")));
        assert_eq!(store.get_str("kept").await, Ok(Some("all the way through")));
        // 5000 numbers and 715 texts, each taking 32 to 40 bytes of flash: some 180 kB through 6 kB (93 erases)
        let erases = ram.0.borrow().erases;
        assert!((60..200).contains(&erases), "{erases} page erases");
        // and a new store reads the same from what is left
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        assert_eq!(store.get_u32("count").await, Ok(Some(4999)));
        assert_eq!(store.get_str("kept").await, Ok(Some("all the way through")));
    });
}

#[test]
fn what_is_refused() {
    block_on(async {
        let mut store: Store<_, 64> = Store::new(Ram::new(2)).unwrap();
        assert_eq!(store.set("", b"x").await, Err(Fault::Name));
        assert_eq!(store.set("seventeen-letters", b"x").await, Err(Fault::Name));
        assert_eq!(store.get("a\0b").await, Err(Fault::Name));
        assert_eq!(store.set("sixteen-letters!", &[7; 48]).await, Ok(()));
        assert_eq!(store.get("sixteen-letters!").await.unwrap(), Some(&[7; 48][..]));
        assert_eq!(store.set("long", &[7; 49]).await, Err(Fault::TooLong));
        assert!(matches!(Store::<_>::new(Ram::new(1)), Err(Fault::Area)));

        // more settings than the pages hold: the store says so, and keeps what it has
        let mut store: Store<_> = Store::new(Ram::new(2)).unwrap();
        let mut stored = 0;
        for i in 0..100 {
            match store.set(&format!("setting-{i}"), &[i as u8; 100]).await {
                Ok(()) => stored += 1,
                Err(e) => {
                    assert_eq!(e, Fault::Full);
                    break;
                }
            }
        }
        assert!((10..20).contains(&stored), "{stored} settings of 100 bytes in two pages");
        assert_eq!(store.get("setting-3").await.unwrap(), Some(&[3; 100][..]));
    });
}
