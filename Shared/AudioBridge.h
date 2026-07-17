#ifndef MAC_MONITOR_VOLUME_AUDIO_BRIDGE_H
#define MAC_MONITOR_VOLUME_AUDIO_BRIDGE_H

#include <stdint.h>

#define MMV_AUDIO_BRIDGE_PROPERTY ((uint32_t)0x6d766162u) /* 'mvab' */
#define MMV_DEVICE_NAME_PROPERTY ((uint32_t)0x6d766e6du) /* 'mvnm' */
#define MMV_BOX_UID "org.macmonitorvolume.audio.box"
#define MMV_AUDIO_CHANNELS 2u
#define MMV_AUDIO_BYTES_PER_FRAME 8u
#define MMV_AUDIO_TRANSFER_FRAMES 512u
#define MMV_AUDIO_RING_FRAMES 32768u

#endif
