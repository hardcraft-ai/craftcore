// SPDX-License-Identifier: Apache-2.0
//! Sealed settings on a flash in memory: what a copy of the flash shows, and what opens where.
#![cfg(feature = "seal")]

mod common;

use common::{block_on, Ram};
use craftcore_store::{Fault, Random, Seal, Store, SEALED};

const BOARD: [u8; 12] = [0x21, 0x00, 0x3a, 0x00, 0x05, 0x51, 0x38, 0x31, 0x39, 0x33, 0x36, 0x30];
const OTHER: [u8; 12] = [0x22, 0x00, 0x3a, 0x00, 0x05, 0x51, 0x38, 0x31, 0x39, 0x33, 0x36, 0x30];
const PASSWORD: &[u8] = b"correct horse battery staple";

/// Bytes that differ every time, which is all these tests ask of them; `left` counts down to a generator that fails
struct Counter {
    next: u8,
    left: usize,
}

impl Counter {
    fn new() -> Self {
        Counter { next: 1, left: usize::MAX }
    }
}

impl Random for Counter {
    async fn fill(&mut self, bytes: &mut [u8]) -> bool {
        if self.left == 0 {
            return false;
        }
        self.left -= 1;
        for b in bytes {
            *b = self.next;
            self.next = self.next.wrapping_mul(13).wrapping_add(7);
        }
        true
    }
}

fn seal(board: &[u8], label: &str) -> Seal<Counter> {
    Seal::new(board, label, Counter::new())
}

fn holds(ram: &Ram, text: &[u8]) -> bool {
    ram.0.borrow().bytes.windows(text.len()).any(|w| w == text)
}

#[test]
fn sealed_is_not_in_the_flash_and_opens_after_a_restart() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        let mut hello = seal(&BOARD, "hello wifi");
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(None));
        store.set("ssid", b"workshop").await.unwrap();
        store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(PASSWORD)));
        assert_eq!(store.get_sealed_str(&hello, "pass").await, Ok(Some("correct horse battery staple")));
        assert!(holds(&ram, b"workshop"), "a plain value is readable in the flash");
        assert!(!holds(&ram, PASSWORD) && !holds(&ram, &PASSWORD[..6]), "a sealed one is not");
        assert_eq!(store.get("pass").await.unwrap().unwrap().len(), PASSWORD.len() + SEALED);

        // a restart: a new store on the same flash, a new seal from the same board and label
        drop(store);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        let mut hello = seal(&BOARD, "hello wifi");
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(PASSWORD)));

        // replaced and removed as any value
        store.set_sealed(&mut hello, "pass", b"another").await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(&b"another"[..])));
        store.set_sealed(&mut hello, "pass", b"").await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(None));
        store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();
        store.remove("pass").await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(None));
    });
}

#[test]
fn another_board_or_label_does_not_open_it() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        let mut hello = seal(&BOARD, "hello wifi");
        store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();

        // the flash copied into another board
        assert_eq!(store.get_sealed(&seal(&OTHER, "hello wifi"), "pass").await, Err(Fault::Seal));
        // another firmware in the same board
        assert_eq!(store.get_sealed(&seal(&BOARD, "meter wifi"), "pass").await, Err(Fault::Seal));
        assert_eq!(store.get_sealed(&seal(&BOARD, "hello wif"), "pass").await, Err(Fault::Seal));
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(PASSWORD)));

        // the other board stores its own over it
        let mut other = seal(&OTHER, "hello wifi");
        store.set_sealed(&mut other, "pass", b"theirs").await.unwrap();
        assert_eq!(store.get_sealed(&other, "pass").await, Ok(Some(&b"theirs"[..])));
        assert_eq!(store.get_sealed(&hello, "pass").await, Err(Fault::Seal));
    });
}

#[test]
fn changed_moved_or_plain_is_refused() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        let mut hello = seal(&BOARD, "hello wifi");
        store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();
        let sealed = store.get("pass").await.unwrap().unwrap().to_vec();

        // every single bit of what is stored
        for bit in 0..sealed.len() * 8 {
            let mut changed = sealed.clone();
            changed[bit / 8] ^= 1 << (bit % 8);
            store.set("try", &changed).await.unwrap();
            assert_eq!(store.get_sealed(&hello, "try").await, Err(Fault::Seal), "bit {bit}");
        }
        // cut short
        for len in 1..sealed.len() {
            store.set("try", &sealed[..len]).await.unwrap();
            assert_eq!(store.get_sealed(&hello, "try").await, Err(Fault::Seal), "{len} bytes");
        }
        // whole, but under another name
        store.set("pass2", &sealed).await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass2").await, Err(Fault::Seal));
        // back under its own
        store.set("pass", &sealed).await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(PASSWORD)));
        // never sealed
        store.set("ssid", b"workshop").await.unwrap();
        assert_eq!(store.get_sealed(&hello, "ssid").await, Err(Fault::Seal));
    });
}

#[test]
fn the_same_value_is_not_written_again_and_a_new_one_looks_new() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        let mut hello = seal(&BOARD, "hello wifi");
        store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();
        let first = store.get("pass").await.unwrap().unwrap().to_vec();
        let writes = ram.0.borrow().writes;
        for _ in 0..100 {
            store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();
        }
        assert_eq!(ram.0.borrow().writes, writes, "nothing written");

        // away and back: the same password is other bytes in the flash, so a copy does not tell that it came back
        store.set_sealed(&mut hello, "pass", b"another").await.unwrap();
        store.set_sealed(&mut hello, "pass", PASSWORD).await.unwrap();
        let second = store.get("pass").await.unwrap().unwrap().to_vec();
        assert_eq!(first.len(), second.len());
        assert_ne!(first[1..25], second[1..25], "a new nonce");
        assert_ne!(first[25..], second[25..]);
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(PASSWORD)));
    });
}

#[test]
fn too_long_and_no_random_bytes() {
    block_on(async {
        let ram = Ram::new(3);
        let mut store: Store<_> = Store::new(ram.clone()).unwrap();
        let mut hello = seal(&BOARD, "hello wifi");
        // 128 bytes of working room: 112 for a value, 71 for a sealed one. A WPA2 password is at most 63.
        let long = [b'x'; 72];
        assert_eq!(store.set_sealed(&mut hello, "pass", &long).await, Err(Fault::TooLong));
        store.set_sealed(&mut hello, "pass", &long[..71]).await.unwrap();
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(&long[..71])));
        assert_eq!(store.set_sealed(&mut hello, "", b"x").await, Err(Fault::Name));

        // the generator fails: nothing is stored, and what was there stays
        let mut broken = Seal::new(&BOARD, "hello wifi", Counter { next: 1, left: 0 });
        assert_eq!(store.set_sealed(&mut broken, "pass", PASSWORD).await, Err(Fault::Random));
        assert_eq!(store.get_sealed(&hello, "pass").await, Ok(Some(&long[..71])));

        // sealed values through the tidying of pages
        for round in 0..300u32 {
            let text = format!("password number {round}");
            store.set_sealed(&mut hello, "pass", text.as_bytes()).await.unwrap();
            assert_eq!(store.get_sealed_str(&hello, "pass").await, Ok(Some(text.as_str())));
        }
        assert!(ram.0.borrow().erases > 0, "pages were erased on the way");
    });
}
