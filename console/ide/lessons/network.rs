// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

use craft::embassy_net::{dns::DnsQueryType, tcp::TcpSocket};

/// The first line of what a web server answers. Every step can fail: a ? gives None at once
async fn first_line(host: &str, buf: &mut [u8; 256]) -> Option<usize> {
    let net = net()?;
    let at = *net.dns_query(host, DnsQueryType::A).await.ok()?.first()?;

    let (mut rx, mut tx) = ([0; 512], [0; 256]);
    let mut socket = TcpSocket::new(net, &mut rx, &mut tx);
    socket.set_timeout(Some(Duration::from_secs(5)));
    socket.connect((at, 80)).await.ok()?;
    socket.write(b"GET / HTTP/1.0\r\nHost: ").await.ok()?;
    socket.write(host.as_bytes()).await.ok()?;
    socket.write(b"\r\n\r\n").await.ok()?;

    let n = socket.read(buf).await.ok()?;
    buf[..n].iter().position(|&c| c == b'\r')
}

struct Lesson;

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        let Some(host) = line.strip_prefix("get ") else { return false };
        let mut buf = [0; 256];
        match first_line(host, &mut buf).await {
            Some(n) => reply.out(&buf[..n]),
            None => reply.text("error: no answer"),
        }
        reply.text("\n");
        true
    }

    fn help(&self) -> &str {
        "++get HOST\n"
    }
}

craft::main!("lesson", Lesson);
