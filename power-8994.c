/*
 * Copyright (c) 2015-2019, The Linux Foundation. All rights reserved.
 * Copyright (C) 2026 The LineageOS Project
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *     * Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 *       copyright notice, this list of conditions and the following
 *       disclaimer in the documentation and/or other materials provided
 *       with the distribution.
 *     * Neither the name of The Linux Foundation nor the names of its
 *       contributors may be used to endorse or promote products derived
 *       from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 * IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * This device's perfd blob exports only the legacy perflock ABI, not perf_hint,
 * so override power_hint_override() to boost via legacy MPCTLV3 single-int opcodes.
 */

#define LOG_NIDEBUG 0

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define LOG_TAG "QTI PowerHAL"
#include <hardware/hardware.h>
#include <hardware/power.h>
#include <log/log.h>

#include "performance.h"
#include "power-common.h"
#include "utils.h"

/* Interaction (scroll / shade-pull / recents) boost: force 2 big cores online,
 * raise cpu4/cpu5 floor to ~1.728 GHz, little to max, SCHED_BOOST_ON to migrate
 * the UI/RenderThread onto the A57s. Held for the gesture only; no idle cost. */
static int interaction_resources[] = {
        0x706,                  /* CPUS_ONLINE_MIN=6 (SoC-wide count; >4 forces  *
                                 * big cores up -> 2 A57 online)                 */
        0x1F11,                 /* CPU4 (big) MIN_FREQ 0x11*100MHz -> ~1728 MHz */
        0x2011,                 /* CPU5 (big) MIN_FREQ          -> ~1728 MHz    */
        CPU0_MIN_FREQ_TURBO_MAX,/* 0x2FE: CPU0 (little) -> max (1555 MHz)       */
        SCHED_BOOST_ON,         /* 0x1E01: bias placement onto big A57 cluster  */
};

/* App / activity launch boost: all 4 big cores online at turbo max + little at
 * max + SCHED_BOOST_ON. Brief, so thermal is fine. */
static int launch_resources[] = {
        0x708,                  /* CPUS_ONLINE_MIN=8 (SoC-wide): force all 4 A57 *
                                 * online                                        */
        CPU4_MIN_FREQ_TURBO_MAX,/* 0x1FFE: CPU4 (big) -> turbo max (1958 MHz)   */
        0x20FE,                 /* CPU5 (big) -> turbo max                      */
        0x21FE,                 /* CPU6 (big) -> turbo max                      */
        CPU7_MIN_FREQ_TURBO_MAX,/* 0x22FE: CPU7 (big) -> turbo max              */
        CPU0_MIN_FREQ_TURBO_MAX,/* 0x2FE: CPU0 (little) -> max (1555 MHz)       */
        SCHED_BOOST_ON,         /* 0x1E01                                       */
};

static int launch_handle = -1;
static int interaction_handle = 0;

/* CHECK_HANDLE and ARRAY_SIZE are provided by power-common.h */

int power_hint_override(power_hint_t hint, void* data) {
    switch (hint) {
        case POWER_HINT_INTERACTION: {
            /* 3000ms floor: hints fire at gesture start; at 1500 the lock expired
             * mid-swipe, core_ctl dropped the A57s and frames ran 2x slower on A53. */
            int duration = 3000;
            if (data) {
                int input_duration = *((int*)data);
                if (input_duration > duration) duration = input_duration;
                if (duration > 5000) duration = 5000;
            }
            /* Transient perflock for `duration` ms; reusing the handle lets perfd
             * coalesce boosts. interaction() is gated behind INTERACTION_BOOST cflag. */
            interaction_handle = interaction_with_handle(
                    interaction_handle, duration, ARRAY_SIZE(interaction_resources),
                    interaction_resources);
            return HINT_HANDLED;
        }
        case POWER_HINT_LAUNCH: {
            if (data) {
                /* launch start */
                if (!CHECK_HANDLE(launch_handle)) {
                    launch_handle = interaction_with_handle(
                            launch_handle, 5000, ARRAY_SIZE(launch_resources), launch_resources);
                    if (!CHECK_HANDLE(launch_handle))
                        ALOGE("Failed to acquire launch boost");
                }
            } else {
                /* launch finished -> release early */
                if (CHECK_HANDLE(launch_handle)) {
                    release_request(launch_handle);
                    launch_handle = -1;
                }
            }
            return HINT_HANDLED;
        }
        default:
            break;
    }
    return HINT_NONE;
}
