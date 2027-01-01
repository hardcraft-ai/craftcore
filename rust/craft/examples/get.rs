// SPDX-License-Identifier: Apache-2.0
//! A board as a client on the network (a Pico W or an ESP board: ++wifi NAME PASSWORD once), then ++get example.com
#![no_std]
#![no_main]
use craft::*;
use craft::embassy_net::{dns::DnsQueryType, tcp::TcpSocket};

struct Get;
impl Device for Get {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        let Some(host) = is_cmd(line, "get") else { return false };
        let host = host.unwrap_or("example.com");
        let Some(net) = net() else {
            reply.text("error: not on a network\n");
            return true;
        };
        let (mut rx, mut tx, mut buf) = ([0; 1024], [0; 256], [0; 256]);
        let mut socket = TcpSocket::new(net, &mut rx, &mut tx);
        socket.set_timeout(Some(Duration::from_secs(5)));
        let answer = async {
            let at = *net.dns_query(host, DnsQueryType::A).await.ok()?.first()?;
            socket.connect((at, 80)).await.ok()?;
            let mut ask = Str::<128>::new();
            let _ = write!(ask, "GET / HTTP/1.0\r\nHost: {host}\r\n\r\n");
            socket.write(ask.as_bytes()).await.ok()?;
            socket.read(&mut buf).await.ok()
        };
        match answer.await {
            Some(n) => reply.out(buf[..n].split(|&c| c == b'\r').next().unwrap_or(b"")),
            None => reply.text("error: no answer"),
        }
        reply.text("\n");
        true
    }
    fn help(&self) -> &str {
        "++get [host]\n"
    }
}

craft::main!("get", Get);
