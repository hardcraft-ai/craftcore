// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

fn fahrenheit(celsius: i32) -> i32 {
    celsius * 9 / 5 + 32
}

struct Lesson;

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        // Some("25"), or None when nothing was given, or when it is another command
        let Some(arg) = line.strip_prefix("f ") else { return false };

        let _ = match arg.parse() {
            Ok(celsius) => writeln!(reply, "{} F", fahrenheit(celsius)),
            Err(_) => writeln!(reply, "{} F", fahrenheit(0)),
        };
        true
    }

    fn help(&self) -> &str {
        "++f CELSIUS\n"
    }
}

craft::main!("lesson", Lesson);
