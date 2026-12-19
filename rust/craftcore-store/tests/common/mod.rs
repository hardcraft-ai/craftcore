// SPDX-License-Identifier: Apache-2.0
//! A flash in memory that behaves as a chip's does, for the tests.
#![allow(dead_code)]

use core::cell::RefCell;
use core::convert::Infallible;
use std::rc::Rc;

use embedded_storage::nor_flash::{ErrorType, NorFlash, ReadNorFlash};

pub const PAGE: usize = 2048;

/// Pages of flash shared with the test, which looks into them and counts: writing only clears bits, in words of
/// eight bytes that are written once, and erasing is by the page
#[derive(Clone)]
pub struct Ram(pub Rc<RefCell<Inner>>);

pub struct Inner {
    pub bytes: Vec<u8>,
    pub erases: usize,
    pub writes: usize,
}

impl Ram {
    pub fn new(pages: usize) -> Self {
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

pub fn block_on<F: core::future::Future>(f: F) -> F::Output {
    let mut f = core::pin::pin!(f);
    let mut cx = core::task::Context::from_waker(core::task::Waker::noop());
    loop {
        if let core::task::Poll::Ready(v) = f.as_mut().poll(&mut cx) {
            return v;
        }
    }
}
