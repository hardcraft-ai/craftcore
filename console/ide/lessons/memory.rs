// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

struct Lesson {
    count: u32,
}

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        match line {
            "count" => {
                // here
                let _ = writeln!(reply, "{}", self.count);
            }
            _ => return false,
        }
        true
    }

    fn help(&self) -> &str {
        "++count\n"
    }
}

craft::main!("lesson", Lesson { count: 0 });
