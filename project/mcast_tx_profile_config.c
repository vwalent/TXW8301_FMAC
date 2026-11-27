/* Customer-built configuration: keep this source outside the SDK archives. */
#include "sys_config.h"
#include <lib/umac/mcast_tx_profile.h>

#if defined(CONFIG_FMAC_MCAST_DSCP_TX_PROFILE)

#ifndef FMAC_MCAST_DSCP_TX_PROFILES
#error "FMAC multicast DSCP profiles require FMAC_MCAST_DSCP_TX_PROFILES(PROFILE)"
#endif

#ifndef FMAC_MCAST_DSCP_TX_TID
#define FMAC_MCAST_DSCP_TX_TID 0
#endif

#define MCAST_TX_PROFILE_VALIDATE_ROW(dscp, bw, mcs)                         \
    typedef char mcast_tx_profile_dscp_valid_##dscp[                        \
        ((dscp) >= 3 && (dscp) <= 63 && (((dscp) - 3) % 4 == 0)) ? 1 : -1];  \
    typedef char mcast_tx_profile_bw_valid_##dscp[                           \
        ((bw) == 1 || (bw) == 2 || (bw) == 4 || (bw) == 8) ? 1 : -1];        \
    typedef char mcast_tx_profile_mcs_valid_##dscp[                          \
        ((mcs) >= 0 && (mcs) <= 7) ? 1 : -1];
FMAC_MCAST_DSCP_TX_PROFILES(MCAST_TX_PROFILE_VALIDATE_ROW)
#undef MCAST_TX_PROFILE_VALIDATE_ROW

enum {
    MCAST_TX_PROFILE_CONFIG_COUNT = 0
#define MCAST_TX_PROFILE_COUNT_ROW(dscp, bw, mcs) + 1
    FMAC_MCAST_DSCP_TX_PROFILES(MCAST_TX_PROFILE_COUNT_ROW)
#undef MCAST_TX_PROFILE_COUNT_ROW
};
typedef char mcast_tx_profile_count_must_be_1_to_16[
    (MCAST_TX_PROFILE_CONFIG_COUNT >= 1 &&
     MCAST_TX_PROFILE_CONFIG_COUNT <= MCAST_TX_PROFILE_MAX_COUNT) ? 1 : -1];
typedef char mcast_tx_profile_tid_must_be_0_to_7[
    (FMAC_MCAST_DSCP_TX_TID >= 0 && FMAC_MCAST_DSCP_TX_TID <= 7) ? 1 : -1];

/* Duplicate case values are a compile-time configuration error. */
static void __attribute__((unused))
mcast_tx_profile_duplicate_dscp_check(uint8 dscp)
{
    switch (dscp) {
#define MCAST_TX_PROFILE_DUPLICATE_CASE(dscp, bw, mcs) case (dscp): break;
        FMAC_MCAST_DSCP_TX_PROFILES(MCAST_TX_PROFILE_DUPLICATE_CASE)
#undef MCAST_TX_PROFILE_DUPLICATE_CASE
    default:
        break;
    }
}

const struct mcast_tx_profile_config fmac_mcast_tx_profile_config = {
    MCAST_TX_PROFILE_CONFIG_COUNT,
    FMAC_MCAST_DSCP_TX_TID,
    {
#define MCAST_TX_PROFILE_ROW(dscp, bw, mcs) {(dscp), (bw), (mcs)},
        FMAC_MCAST_DSCP_TX_PROFILES(MCAST_TX_PROFILE_ROW)
#undef MCAST_TX_PROFILE_ROW
    }
};

#endif /* CONFIG_FMAC_MCAST_DSCP_TX_PROFILE */
