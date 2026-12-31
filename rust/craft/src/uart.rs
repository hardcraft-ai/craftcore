// SPDX-License-Identifier: Apache-2.0
//! A UART as the link of the line protocol, 115200 baud, 8N1: on these boards it goes to the serial port of the debugger
//! that is on them. The chip's file has the UART itself; what it received goes into a ring in its interrupt, so that a
//! long reply sent meanwhile loses none.
use core::cell::UnsafeCell;
use core::future::{poll_fn, Future};
use core::sync::atomic::{AtomicUsize, Ordering};
use core::task::Poll;

use craftcore::{Craft, Device};
use embassy_futures::join::join;

use crate::chip::{uart_ready, uart_send};
use crate::link::{lines, Chip, Event, Link};

const RING: usize = 512;

pub(crate) struct Ring {
    buf: UnsafeCell<[u8; RING]>,
    /// how many bytes have come and gone: the interrupt writes the first, the program the second
    came: AtomicUsize,
    went: AtomicUsize,
}
// SAFETY: a byte is written before `came` says so, and not written over before `went` says that it was read
unsafe impl Sync for Ring {}

pub(crate) static RECEIVED: Ring =
    Ring { buf: UnsafeCell::new([0; RING]), came: AtomicUsize::new(0), went: AtomicUsize::new(0) };

impl Ring {
    /// From the UART's interrupt only. What does not fit is dropped.
    pub(crate) fn push(&self, c: u8) {
        let came = self.came.load(Ordering::Relaxed);
        if came.wrapping_sub(self.went.load(Ordering::Acquire)) < RING {
            // SAFETY: the place is free, and the program does not look at it yet
            unsafe { (self.buf.get() as *mut u8).add(came % RING).write(c) };
            self.came.store(came.wrapping_add(1), Ordering::Release);
        }
    }

    fn pop(&self) -> Option<u8> {
        let went = self.went.load(Ordering::Relaxed);
        if went == self.came.load(Ordering::Acquire) {
            return None;
        }
        // SAFETY: the interrupt has written it, and leaves it alone until `went` moves
        let c = unsafe { (self.buf.get() as *const u8).add(went % RING).read() };
        self.went.store(went.wrapping_add(1), Ordering::Release);
        Some(c)
    }
}

struct Port;

impl Link for Port {
    async fn next(&mut self, buf: &mut [u8; 64]) -> Event {
        // the interrupt has woken the core, and everything is looked at again then: no waker is needed
        poll_fn(|_| {
            #[cfg(feature = "simg301")]
            if crate::chip::uart_garbled() {
                while RECEIVED.pop().is_some() {}
                return Poll::Ready(Event::Garbled);
            }
            let mut n = 0;
            while let Some(c) = (n < buf.len()).then(|| RECEIVED.pop()).flatten() {
                buf[n] = c;
                n += 1;
            }
            if n > 0 {
                Poll::Ready(Event::Bytes(n))
            } else {
                Poll::Pending
            }
        })
        .await
    }

    async fn write(&mut self, data: &[u8]) {
        for &c in data {
            // the program has its turns meanwhile
            poll_fn(|cx| {
                if uart_ready() {
                    return Poll::Ready(());
                }
                cx.waker().wake_by_ref();
                Poll::Pending
            })
            .await;
            uart_send(c);
        }
    }
}

/// Runs the lines that come from the UART and the program's own part.
pub(crate) async fn run<C: Chip, V: Device>(craft: &mut Craft<C, V>, app: impl Future) {
    join(lines(&mut Port, craft), app).await;
}
