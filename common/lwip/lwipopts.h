// SPDX-License-Identifier: Apache-2.0
// lwIP's settings for netline.c on a chip with RAM to spare: no operating system, IPv4, DHCP (an address of its own
// making when nobody answers), mDNS, TCP and UDP.
#pragma once

#define NO_SYS                      1
#define SYS_LIGHTWEIGHT_PROT        0           // nothing calls lwIP from an interrupt
#define LWIP_SOCKET                 0
#define LWIP_NETCONN                0
#define MEM_ALIGNMENT               4
#define MEM_SIZE                    32000
#define PBUF_POOL_SIZE              32
#define PBUF_POOL_BUFSIZE           1536
#define MEMP_NUM_TCP_SEG            64
#define MEMP_NUM_UDP_PCB            6
#define MEMP_NUM_ARP_QUEUE          10
#define MEMP_NUM_SYS_TIMEOUT        (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 8)
#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    0
#define LWIP_AUTOIP                 1
#define LWIP_DHCP_AUTOIP_COOP       1
#define LWIP_DHCP_AUTOIP_COOP_TRIES 5
#define LWIP_IGMP                   1
#define LWIP_DNS                    1
#define TCP_MSS                     1460
#define TCP_WND                     (8 * TCP_MSS)
#define TCP_SND_BUF                 (8 * TCP_MSS)
#define TCP_SND_QUEUELEN            ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))
#define LWIP_TCP_KEEPALIVE          1
#define LWIP_NETIF_HOSTNAME         1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NETIF_EXT_STATUS_CALLBACK 1        // mDNS announces itself when the link or the address changes
#define LWIP_NUM_NETIF_CLIENT_DATA  1
#define LWIP_MDNS_RESPONDER         1
#define MDNS_MAX_SERVICES           1
#define LWIP_CHKSUM_ALGORITHM       3
#define LWIP_STATS                  0
