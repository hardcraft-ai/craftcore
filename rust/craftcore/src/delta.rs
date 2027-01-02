// SPDX-License-Identifier: Apache-2.0
//! A new program told as its difference from the one that runs: what `++fw delta` receives. How it is written is in
//! the C craftcore's `common/delta.h`, and `console/delta.js` makes it.
//!
//! This is the reading of it only: [`Delta::next`] says what the new program goes on with, and [`fw`](crate::fw) has
//! the flash.

/// The stream is not a difference between these two programs.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) struct Unfit;

/// What the new program goes on with.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) enum Piece {
    Byte(u8),
    /// `len` bytes of the old program, from `from` on
    Copy { from: u32, len: usize },
}

/// One call's share of the work: the bytes given, how many of them are done with, and how much may still be written.
pub(crate) struct Turn<'a> {
    input: &'a [u8],
    taken: usize,
    room: u32,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum At {
    Literals,
    Literal,
    Length,
    From,
    Right,
    Copy,
    Wrong,
    Correction,
}

pub(crate) struct Delta {
    /// Bytes of the new program and of the old
    size: u32,
    old_size: u32,
    /// Bytes of the new program so far
    out: u32,
    at: At,
    number: u32,
    shift: u32,
    /// What is left of a step's copy and its corrections, and of the run of bytes at hand
    left: u32,
    run: u32,
    from: u32,
    held: bool,
}

impl Delta {
    pub(crate) const fn new(size: u32, old_size: u32) -> Self {
        Self { size, old_size, out: 0, at: At::Literals, number: 0, shift: 0, left: 0, run: 0, from: 0, held: false }
    }

    /// Starts on the stream's next bytes. At most `room` bytes of the program come of one turn, so that it never takes
    /// long however much a step copies: [`Turn::taken`] says how many of the bytes it is done with, and the rest are
    /// given again at the start of the next.
    pub(crate) fn turn<'a>(&mut self, input: &'a [u8], room: u32) -> Turn<'a> {
        // the number of the copy that goes on
        let taken = (self.held && !input.is_empty()) as usize;
        self.held &= taken == 0;
        Turn { input, taken, room }
    }

    /// The next piece, at most `most` bytes of it; `None` when the turn or the program is at its end.
    pub(crate) fn next(&mut self, turn: &mut Turn<'_>, most: usize) -> Result<Option<Piece>, Unfit> {
        while self.out < self.size {
            if self.at == At::Copy {
                if self.run == 0 {
                    self.at = if self.left != 0 { At::Wrong } else { At::Literals };
                    continue;
                }
                if turn.room == 0 {
                    // The number that started this copy counts as taken only when the copy is done: the sender gives
                    // it again until then, and so always has something to send
                    self.held = true;
                    turn.taken = turn.taken.saturating_sub(1);
                    return Ok(None);
                }
                let (from, len) = (self.from, self.run.min(turn.room).min(most as u32));
                self.from += len;
                self.out += len;
                self.run -= len;
                self.left -= len;
                turn.room -= len;
                return Ok(Some(Piece::Copy { from, len: len as usize }));
            }
            if turn.room == 0 {
                return Ok(None);
            }
            let Some(&byte) = turn.input.get(turn.taken) else { return Ok(None) };
            turn.taken += 1;
            if matches!(self.at, At::Literal | At::Correction) {
                self.out += 1;
                self.run -= 1;
                turn.room -= 1;
                if self.at == At::Correction {
                    self.from += 1;
                    self.left -= 1;
                }
                if self.run == 0 {
                    self.at = match self.at {
                        At::Literal => At::Length,
                        _ if self.left != 0 => At::Right,
                        _ => At::Literals,
                    };
                }
                return Ok(Some(Piece::Byte(byte)));
            }
            // a number, seven bits a byte
            if self.shift > 28 || (self.shift == 28 && byte > 15) {
                return Err(Unfit);
            }
            self.number |= ((byte & 127) as u32) << self.shift;
            self.shift += 7;
            if byte & 128 != 0 {
                continue;
            }
            let n = self.number;
            (self.number, self.shift) = (0, 0);
            self.step(n)?;
        }
        Ok(None)
    }

    fn step(&mut self, n: u32) -> Result<(), Unfit> {
        let fits = match self.at {
            At::Literals => n <= self.size - self.out,
            At::Length => n != 0 && n <= self.size - self.out,
            At::Right => n <= self.left,
            At::Wrong => n != 0 && n <= self.left,
            _ => true,
        };
        if !fits {
            return Err(Unfit);
        }
        self.at = match self.at {
            At::Literals => {
                self.run = n;
                self.from = self.from.wrapping_add(n);
                if n != 0 { At::Literal } else { At::Length }
            }
            At::Length => {
                self.left = n;
                At::From
            }
            At::From => {
                self.from = self.from.wrapping_add(n >> 1 ^ 0u32.wrapping_sub(n & 1)); // zigzag
                if self.from > self.old_size || self.left > self.old_size - self.from {
                    return Err(Unfit);
                }
                At::Right
            }
            At::Right => {
                self.run = n;
                At::Copy
            }
            _ => {
                self.run = n;
                At::Correction
            }
        };
        Ok(())
    }

    /// Is the new program whole?
    pub(crate) fn whole(&self) -> bool {
        self.out == self.size
    }
}

impl Turn<'_> {
    pub(crate) fn taken(&self) -> u32 {
        self.taken as u32
    }
}

#[cfg(test)]
mod tests {
    use std::vec::Vec;

    use super::*;

    /// The whole of a stream, `piece` bytes at a time, as `++fw data` goes on from what the last one took
    fn apply(old: &[u8], size: u32, stream: &[u8], piece: usize, room: u32) -> Result<(Vec<u8>, usize), Unfit> {
        let (mut d, mut new, mut at) = (Delta::new(size, old.len() as u32), Vec::new(), 0);
        for _ in 0..10_000 {
            if d.whole() || at == stream.len() {
                return Ok((new, at));
            }
            let mut turn = d.turn(&stream[at..(at + piece).min(stream.len())], room);
            let before = new.len();
            while let Some(p) = d.next(&mut turn, 64)? {
                match p {
                    Piece::Byte(b) => new.push(b),
                    Piece::Copy { from, len } => new.extend_from_slice(&old[from as usize..][..len]),
                }
            }
            assert!(new.len() - before <= room as usize);
            at += turn.taken() as usize;
        }
        panic!("no progress");
    }

    #[test]
    fn every_step_in_pieces_of_every_size() {
        let old: Vec<u8> = (0..1000u32).map(|i| (i * 7 + i / 256) as u8).collect();
        let stream = [
            2, 1, 2, 0x90, 3, 198, 1, 100, 1, 0xee, 0xab, 2, // "1 2", 400 bytes from 101: 100 right, one not, 299 right
            0, 10, 0xd7, 7, 10, // ten bytes from 501 back to 9
            3, 7, 8, 9, // and three at the end
        ];
        let mut new = std::vec![1, 2];
        new.extend_from_slice(&old[101..501]);
        new[102] = 0xee;
        new.extend_from_slice(&old[9..19]);
        new.extend_from_slice(&[7, 8, 9]);
        for piece in 1..=stream.len() {
            for room in [1, 2, 63, 64, 65, 400, 8192] {
                assert_eq!(apply(&old, new.len() as u32, &stream, piece, room), Ok((new.clone(), stream.len())), "{piece} {room}");
            }
        }
    }

    #[test]
    fn what_does_not_fit() {
        let old = [5; 100];
        for stream in [
            &[11][..],                                // more literals than the program has
            &[0, 0],                                  // a copy of nothing
            &[0, 11],                                 // longer than the program
            &[0, 10, 1],                              // from before the old one
            &[0, 10, 182, 1],                         // from 91: past its end
            &[0, 10, 0xff, 0xff, 0xff, 0xff, 15],     // from far away
            &[0, 10, 0, 11],                          // more right ones than the copy has
            &[0, 10, 0, 5, 0],                        // a correction of nothing
            &[0, 10, 0, 5, 6],                        // longer than the copy
            &[0xff, 0xff, 0xff, 0xff, 16],            // a number of more than 32 bits
            &[0x80, 0x80, 0x80, 0x80, 0x80, 0],
        ] {
            assert_eq!(apply(&old, 10, stream, 288, 8192), Err(Unfit), "{stream:?}");
        }
        assert_eq!(apply(&old, 10, &[0, 10, 180, 1, 10], 288, 8192), Ok((std::vec![5; 10], 5)));
    }
}
