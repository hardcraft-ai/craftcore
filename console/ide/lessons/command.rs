// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

struct Lesson;

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        match line {
            "hello" => reply.text("Hello!\n"),
            _ => return false, // not one of ours
        }
        true
    }

    fn help(&self) -> &str {
        "++hello  ++joke\n"
    }
}

craft::main!("lesson", Lesson);
