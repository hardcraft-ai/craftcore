// SPDX-License-Identifier: Apache-2.0
//! The Bluetooth part of the CYW43439: cyw43 speaks HCI by an older crate than the Bluetooth host does, and the packets go
//! from one to the other as their bytes.
use bt_hci::{HostToControllerPacket, WriteHci};
use bt_hci_transport::{PacketKind, PacketToController, PacketToHost, ReadHciError};
use cyw43::bluetooth::BtDriver;

/// The driver, as the host wants it
pub(super) struct Hci<'d>(pub(super) BtDriver<'d>);

/// A packet of the kind `K`, in bytes
struct Bytes<'a, const K: u8>(&'a [u8]);

impl<const K: u8> WriteHci for Bytes<'_, K> {
    fn size(&self) -> usize {
        self.0.len()
    }
    fn write_hci<W: embedded_io::Write>(&self, mut to: W) -> Result<(), W::Error> {
        to.write_all(self.0)
    }
    async fn write_hci_async<W: embedded_io_async::Write>(&self, mut to: W) -> Result<(), W::Error> {
        to.write_all(self.0).await
    }
}
impl<const K: u8> HostToControllerPacket for Bytes<'_, K> {
    const KIND: bt_hci::PacketKind = if K == 1 { bt_hci::PacketKind::Cmd } else { bt_hci::PacketKind::AclData };
}

/// The longest packet: 251 bytes of data and its head, or 255 of a command or an event
const PACKET: usize = 262;

#[derive(Debug)]
pub(super) struct HciFault;
impl embedded_io::Error for HciFault {
    fn kind(&self) -> embedded_io::ErrorKind {
        embedded_io::ErrorKind::Other
    }
}
impl core::fmt::Display for HciFault {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        f.write_str("HCI")
    }
}
impl core::error::Error for HciFault {}
impl<E: embedded_io::Error> From<ReadHciError<E>> for HciFault {
    fn from(_: ReadHciError<E>) -> Self {
        HciFault
    }
}
impl embedded_io::ErrorType for &Hci<'_> {
    type Error = HciFault;
}
impl bt_hci_transport::Transport for &Hci<'_> {
    async fn read<'a, P: PacketToHost<'a>>(&self, rx: &'a mut [u8]) -> Result<P, HciFault> {
        let mut packet = [0u8; PACKET];
        bt_hci::transport::Transport::read(&self.0, &mut packet).await.map_err(|_| HciFault)?;
        let mut from = &packet[..];
        let kind = PacketKind::read(&mut from)?;
        Ok(P::read_hci(kind, &mut from, rx)?)
    }
    async fn write<P: PacketToController>(&self, p: &P) -> Result<(), HciFault> {
        let mut packet = [0u8; PACKET];
        let n = p.size();
        p.write_hci(packet.get_mut(..n).ok_or(HciFault)?).map_err(|_| HciFault)?;
        let packet = &packet[..n];
        match P::KIND {
            PacketKind::Cmd => bt_hci::transport::Transport::write(&self.0, &Bytes::<1>(packet)).await,
            _ => bt_hci::transport::Transport::write(&self.0, &Bytes::<2>(packet)).await,
        }
        .map_err(|_| HciFault)
    }
}
