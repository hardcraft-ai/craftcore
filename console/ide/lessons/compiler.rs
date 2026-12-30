// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

/// 1 + 2 + 3 + ... + last
fn sum(last: u32) -> u32 {
    let total = 0;
    for n in 1..=last {
        total += n;
    }
    total
}

struct Lesson;

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        match line {
            "sum" => {
                let _ = writeln!(reply, "{}", sum(10));
            }
            _ => return false,
        }
        true
    }

    fn help(&self) -> &str {
        "++sum\n"
    }
}

craft::main!("lesson", Lesson);
