/* SPDX-License-Identifier: MIT */
/* Registers of an Ethernet transceiver as IEEE 802.3 defines them (clauses 22, 28, 40 and 45). */
#ifndef LL_PHY_H
#define LL_PHY_H

#include "ethtool.h"

#define MII_BMCR 0
#define MII_BMSR 1
#define MII_PHYSID1 2
#define MII_PHYSID2 3
#define MII_ADVERTISE 4
#define MII_LPA 5
#define MII_EXPANSION 6
#define MII_CTRL1000 9
#define MII_STAT1000 10
#define MII_MMD_CTRL 13
#define MII_MMD_DATA 14
#define MII_ESTATUS 15

#define BMCR_SPEED1000 0x0040
#define BMCR_CTST 0x0080
#define BMCR_FULLDPLX 0x0100
#define BMCR_ANRESTART 0x0200
#define BMCR_ISOLATE 0x0400
#define BMCR_PDOWN 0x0800
#define BMCR_ANENABLE 0x1000
#define BMCR_SPEED100 0x2000
#define BMCR_LOOPBACK 0x4000
#define BMCR_RESET 0x8000

#define BMSR_ERCAP 0x0001
#define BMSR_JCD 0x0002
#define BMSR_LSTATUS 0x0004
#define BMSR_ANEGCAPABLE 0x0008
#define BMSR_RFAULT 0x0010
#define BMSR_ANEGCOMPLETE 0x0020
#define BMSR_ESTATEN 0x0100
#define BMSR_100HALF2 0x0200
#define BMSR_100FULL2 0x0400
#define BMSR_10HALF 0x0800
#define BMSR_10FULL 0x1000
#define BMSR_100HALF 0x2000
#define BMSR_100FULL 0x4000

/* The same layout in our advertisement and in the partner's. */
#define ADVERTISE_CSMA 0x0001
#define ADVERTISE_10HALF 0x0020
#define ADVERTISE_10FULL 0x0040
#define ADVERTISE_100HALF 0x0080
#define ADVERTISE_100FULL 0x0100
#define ADVERTISE_PAUSE_CAP 0x0400
#define ADVERTISE_PAUSE_ASYM 0x0800
#define ADVERTISE_ALL (ADVERTISE_10HALF | ADVERTISE_10FULL | ADVERTISE_100HALF | ADVERTISE_100FULL)
#define LPA_10HALF 0x0020
#define LPA_10FULL 0x0040
#define LPA_100HALF 0x0080
#define LPA_100FULL 0x0100
#define LPA_PAUSE_CAP 0x0400
#define LPA_PAUSE_ASYM 0x0800
#define LPA_LPACK 0x4000

#define EXPANSION_NWAY 0x0001
#define EXPANSION_ENABLENPAGE 0x0004

#define ADVERTISE_1000HALF 0x0100
#define ADVERTISE_1000FULL 0x0200
#define CTL1000_AS_MASTER 0x0800
#define CTL1000_ENABLE_MASTER 0x1000
#define LPA_1000HALF 0x0400
#define LPA_1000FULL 0x0800
#define LPA_1000REMRXOK 0x1000
#define LPA_1000LOCALRXOK 0x2000

#define ESTATUS_1000_THALF 0x1000
#define ESTATUS_1000_TFULL 0x2000

/* Energy Efficient Ethernet. */
#define MDIO_EEE_100TX 0x0002
#define MDIO_EEE_1000T 0x0004

struct mii_ioctl_data {
	u16 phy_id, reg_num, val_in, val_out;
};
struct ifreq {
	struct mii_ioctl_data mii;
};
#define if_mii(request) (&(request)->mii)
#define SIOCGMIIPHY 0x8947
#define SIOCGMIIREG 0x8948
#define SIOCSMIIREG 0x8949

/* Between settings and registers. Only the settings interface uses these. */
u32 mii_lpa_to_ethtool_lpa_t(u32 partner);
u32 mii_stat1000_to_ethtool_lpa_t(u32 status);
void mii_eee_cap1_mod_linkmode_t(unsigned long *modes, u32 capability);
u32 linkmode_to_mii_eee_cap1_t(unsigned long *modes);

#endif
