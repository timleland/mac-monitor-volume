/*
 * MacMonitorVolumeAgent
 *
 * Routes MacMonitorVolume output samples from the HAL driver's private Core
 * Audio property to an automatically detected physical HDMI/DisplayPort monitor and
 * mirrors native macOS volume/mute controls with MCCS over DDC/CI.
 *
 * The DDC transport is adapted from MonitorControl's MIT-licensed Apple Silicon
 * implementation. See THIRD_PARTY_NOTICES.md in the project root.
 */

#include <AudioToolbox/AudioHardwareService.h>
#include <AudioToolbox/AudioQueue.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <ctype.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../Shared/AudioBridge.h"

#define PROXY_UID CFSTR("org.macmonitorvolume.audio.device")
#define BOX_UID CFSTR(MMV_BOX_UID)
#define LEGACY_BOX_UID CFSTR("MacMonitorVolume_Box_UID")
#define BUFFER_FRAMES 512
#define OUTPUT_BUFFER_COUNT 4
#define BYTES_PER_FRAME 8
#define VCP_AUDIO_VOLUME 0x62
#define VCP_AUDIO_MUTE 0x8D

typedef CFTypeRef IOAVServiceRef;
extern IOAVServiceRef IOAVServiceCreateWithService(CFAllocatorRef allocator, io_service_t service);
extern IOReturn IOAVServiceReadI2C(IOAVServiceRef service, uint32_t chipAddress,
                                   uint32_t offset, void *outputBuffer,
                                   uint32_t outputBufferSize);
extern IOReturn IOAVServiceWriteI2C(IOAVServiceRef service, uint32_t chipAddress,
                                    uint32_t dataAddress, void *inputBuffer,
                                    uint32_t inputBufferSize);

static AudioObjectID gProxyDevice = kAudioObjectUnknown;
static AudioObjectID gBoxObject = kAudioObjectUnknown;
static AudioObjectID gTargetDevice = kAudioObjectUnknown;
static AudioQueueRef gOutputQueue = NULL;
static IOAVServiceRef gDDCService = NULL;
static atomic_bool gVolumeDirty = true;
static atomic_bool gAudioPathConfirmed = false;
static atomic_int gOutputQueueError = noErr;
static atomic_uint_fast64_t gOutputCallbackCount = 0;
static volatile sig_atomic_t gShouldStop = 0;
static UInt16 gMonitorVolumeMaximum = 100;
static bool gMonitorSupportsMuteVCP = false;
static const AudioObjectPropertyAddress kProxyVolumeAddress = {
    kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
    kAudioObjectPropertyScopeOutput,
    kAudioObjectPropertyElementMain
};
static const AudioObjectPropertyAddress kProxyMuteAddress = {
    kAudioDevicePropertyMute,
    kAudioObjectPropertyScopeOutput,
    kAudioObjectPropertyElementMain
};

static bool ddc_read_vcp_for_service(IOAVServiceRef service, UInt8 command,
                                     UInt16 *current, UInt16 *maximum);

static void print_osstatus(const char *operation, OSStatus status) {
    char code[5] = {0};
    UInt32 value = CFSwapInt32HostToBig((UInt32)status);
    memcpy(code, &value, 4);
    bool printable = true;
    for (int i = 0; i < 4; ++i) {
        if (code[i] < 32 || code[i] > 126) printable = false;
    }
    if (printable) {
        fprintf(stderr, "%s failed: %d ('%s')\n", operation, (int)status, code);
    } else {
        fprintf(stderr, "%s failed: %d\n", operation, (int)status);
    }
}

static AudioObjectID audio_device_for_uid(CFStringRef uid) {
    AudioObjectPropertyAddress address = {
        kAudioHardwarePropertyTranslateUIDToDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    AudioObjectID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    OSStatus status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &address,
                                                 sizeof(uid), &uid, &size, &device);
    return status == noErr ? device : kAudioObjectUnknown;
}

static AudioObjectID audio_box_for_uid(CFStringRef uid) {
    AudioObjectPropertyAddress address = {
        kAudioHardwarePropertyTranslateUIDToBox,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    AudioObjectID box = kAudioObjectUnknown;
    UInt32 size = sizeof(box);
    OSStatus status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &address,
                                                 sizeof(uid), &uid, &size, &box);
    return status == noErr ? box : kAudioObjectUnknown;
}

static bool set_proxy_available(bool available) {
    if (gBoxObject == kAudioObjectUnknown) {
        gBoxObject = audio_box_for_uid(BOX_UID);
        if (gBoxObject == kAudioObjectUnknown) {
            gBoxObject = audio_box_for_uid(LEGACY_BOX_UID);
        }
    }
    if (gBoxObject == kAudioObjectUnknown) return false;
    AudioObjectPropertyAddress address = {
        kAudioBoxPropertyAcquired,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 acquired = available ? 1u : 0u;
    OSStatus status = AudioObjectSetPropertyData(gBoxObject, &address, 0, NULL,
                                                  sizeof(acquired), &acquired);
    if (status != noErr) print_osstatus(available ? "publish controlled output"
                                                  : "remove controlled output", status);
    return status == noErr;
}

static AudioObjectID wait_for_proxy_device(void) {
    for (int attempt = 0; attempt < 40; ++attempt) {
        AudioObjectID device = audio_device_for_uid(PROXY_UID);
        if (device != kAudioObjectUnknown) return device;
        usleep(50000);
    }
    return kAudioObjectUnknown;
}

static CFStringRef copy_device_string(AudioObjectID device,
                                      AudioObjectPropertySelector selector) {
    AudioObjectPropertyAddress address = {
        selector,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    CFStringRef value = NULL;
    UInt32 size = sizeof(value);
    if (AudioObjectGetPropertyData(device, &address, 0, NULL, &size, &value) != noErr) {
        return NULL;
    }
    return value;
}

static bool get_device_uint32(AudioObjectID device,
                              AudioObjectPropertySelector selector,
                              AudioObjectPropertyScope scope,
                              UInt32 *value) {
    AudioObjectPropertyAddress address = {
        selector,
        scope,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = sizeof(*value);
    return AudioObjectGetPropertyData(device, &address, 0, NULL, &size, value) == noErr;
}

static UInt32 device_output_channel_count(AudioObjectID device) {
    AudioObjectPropertyAddress address = {
        kAudioDevicePropertyStreamConfiguration,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(device, &address, 0, NULL, &size) != noErr || size == 0) {
        return 0;
    }
    AudioBufferList *buffers = calloc(1, size);
    if (!buffers) return 0;
    if (AudioObjectGetPropertyData(device, &address, 0, NULL, &size, buffers) != noErr) {
        free(buffers);
        return 0;
    }
    UInt32 channels = 0;
    for (UInt32 i = 0; i < buffers->mNumberBuffers; ++i) {
        channels += buffers->mBuffers[i].mNumberChannels;
    }
    free(buffers);
    return channels;
}

static AudioObjectID default_output_device(void) {
    AudioObjectPropertyAddress address = {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    AudioObjectID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL,
                                   &size, &device) != noErr) {
        return kAudioObjectUnknown;
    }
    return device;
}

static bool is_monitor_audio_transport(UInt32 transport) {
    return transport == kAudioDeviceTransportTypeHDMI ||
           transport == kAudioDeviceTransportTypeDisplayPort ||
           transport == kAudioDeviceTransportTypeThunderbolt;
}

static bool is_monitor_audio_device(AudioObjectID device) {
    if (device == kAudioObjectUnknown || device_output_channel_count(device) == 0) {
        return false;
    }
    UInt32 alive = 0;
    UInt32 transport = 0;
    return get_device_uint32(device, kAudioDevicePropertyDeviceIsAlive,
                             kAudioObjectPropertyScopeGlobal, &alive) && alive != 0 &&
           get_device_uint32(device, kAudioDevicePropertyTransportType,
                             kAudioObjectPropertyScopeGlobal, &transport) &&
           is_monitor_audio_transport(transport);
}

static AudioObjectID find_monitor_audio_device(void) {
    AudioObjectPropertyAddress address = {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, NULL,
                                       &size) != noErr || size == 0) {
        return kAudioObjectUnknown;
    }
    AudioObjectID *devices = calloc(1, size);
    if (!devices) return kAudioObjectUnknown;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL,
                                   &size, devices) != noErr) {
        free(devices);
        return kAudioObjectUnknown;
    }

    AudioObjectID defaultDevice = default_output_device();
    AudioObjectID fallback = kAudioObjectUnknown;
    UInt32 count = size / sizeof(AudioObjectID);
    for (UInt32 i = 0; i < count; ++i) {
        if (devices[i] == gProxyDevice || device_output_channel_count(devices[i]) == 0) continue;
        UInt32 transport = 0;
        if (!get_device_uint32(devices[i], kAudioDevicePropertyTransportType,
                               kAudioObjectPropertyScopeGlobal, &transport) ||
            !is_monitor_audio_transport(transport)) continue;

        if (devices[i] == defaultDevice) {
            fallback = devices[i];
            break;
        }
        if (fallback == kAudioObjectUnknown) fallback = devices[i];
    }
    free(devices);
    return fallback;
}

static AudioObjectID find_fallback_output_device(void) {
    AudioObjectPropertyAddress address = {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, NULL,
                                       &size) != noErr || size == 0) {
        return kAudioObjectUnknown;
    }
    AudioObjectID *devices = calloc(1, size);
    if (!devices) return kAudioObjectUnknown;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL,
                                   &size, devices) != noErr) {
        free(devices);
        return kAudioObjectUnknown;
    }

    AudioObjectID proxy = gProxyDevice != kAudioObjectUnknown
        ? gProxyDevice : audio_device_for_uid(PROXY_UID);
    AudioObjectID fallback = kAudioObjectUnknown;
    UInt32 count = size / sizeof(AudioObjectID);
    for (UInt32 i = 0; i < count; ++i) {
        if (devices[i] == proxy || device_output_channel_count(devices[i]) == 0) continue;
        UInt32 alive = 0;
        if (!get_device_uint32(devices[i], kAudioDevicePropertyDeviceIsAlive,
                               kAudioObjectPropertyScopeGlobal, &alive) || alive == 0) continue;
        UInt32 transport = 0;
        if (get_device_uint32(devices[i], kAudioDevicePropertyTransportType,
                              kAudioObjectPropertyScopeGlobal, &transport) &&
            transport == kAudioDeviceTransportTypeBuiltIn) {
            fallback = devices[i];
            break;
        }
        if (fallback == kAudioObjectUnknown) fallback = devices[i];
    }
    free(devices);
    return fallback;
}

static bool set_default_device(AudioObjectID device) {
    const AudioObjectPropertySelector selectors[] = {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioHardwarePropertyDefaultSystemOutputDevice
    };
    bool success = true;
    for (size_t i = 0; i < sizeof(selectors) / sizeof(selectors[0]); ++i) {
        AudioObjectPropertyAddress address = {
            selectors[i],
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain
        };
        OSStatus status = AudioObjectSetPropertyData(kAudioObjectSystemObject, &address,
                                                     0, NULL, sizeof(device), &device);
        if (status != noErr) {
            print_osstatus("select default audio device", status);
            success = false;
        }
    }
    return success;
}

static void remove_proxy_safely(void) {
    AudioObjectID proxy = gProxyDevice != kAudioObjectUnknown
        ? gProxyDevice : audio_device_for_uid(PROXY_UID);
    if (proxy != kAudioObjectUnknown && default_output_device() == proxy) {
        AudioObjectID fallback = is_monitor_audio_device(gTargetDevice)
            ? gTargetDevice : find_fallback_output_device();
        if (fallback != kAudioObjectUnknown) (void)set_default_device(fallback);
    }
    (void)set_proxy_available(false);
}

static bool set_proxy_name(CFStringRef monitorName) {
    if (!monitorName) return false;
    CFStringRef controlledName = CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
                                                           CFSTR("%@ (Controlled)"),
                                                           monitorName);
    if (!controlledName) return false;
    AudioObjectPropertyAddress address = {
        MMV_DEVICE_NAME_PROPERTY,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    OSStatus status = AudioObjectSetPropertyData(gProxyDevice, &address, 0, NULL,
                                                  sizeof(controlledName),
                                                  &controlledName);
    CFRelease(controlledName);
    if (status != noErr) print_osstatus("name controlled monitor output", status);
    return status == noErr;
}

static CFStringRef copy_friendly_monitor_name(CFStringRef monitorName) {
    char name[256] = {0};
    if (!monitorName || !CFStringGetCString(monitorName, name, sizeof(name),
                                             kCFStringEncodingUTF8)) {
        return monitorName ? CFStringCreateCopy(kCFAllocatorDefault, monitorName) : NULL;
    }
    size_t vendorLength = strcspn(name, " ");
    bool uppercaseVendor = vendorLength >= 4;
    for (size_t i = 0; i < vendorLength && uppercaseVendor; ++i) {
        uppercaseVendor = isalpha((unsigned char)name[i]) &&
                          isupper((unsigned char)name[i]);
    }
    if (uppercaseVendor) {
        for (size_t i = 1; i < vendorLength; ++i) {
            name[i] = (char)tolower((unsigned char)name[i]);
        }
    }
    return CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
}

static UInt8 ddc_checksum(UInt8 seed, const UInt8 *bytes, size_t count) {
    UInt8 value = seed;
    for (size_t i = 0; i < count; ++i) value ^= bytes[i];
    return value;
}

static IOAVServiceRef create_volume_ddc_service(void) {
    io_iterator_t iterator = IO_OBJECT_NULL;
    CFMutableDictionaryRef matching = IOServiceMatching("DCPAVServiceProxy");
    if (!matching || IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) != KERN_SUCCESS) {
        return NULL;
    }

    IOAVServiceRef result = NULL;
    io_service_t entry;
    while ((entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        CFTypeRef location = IORegistryEntryCreateCFProperty(entry, CFSTR("Location"),
                                                             kCFAllocatorDefault, 0);
        bool external = location && CFGetTypeID(location) == CFStringGetTypeID() &&
                        CFStringCompare((CFStringRef)location, CFSTR("External"), 0) == kCFCompareEqualTo;
        if (location) CFRelease(location);
        if (external) {
            IOAVServiceRef candidate = IOAVServiceCreateWithService(kCFAllocatorDefault, entry);
            if (candidate) {
                UInt16 current = 0, maximum = 0;
                if (ddc_read_vcp_for_service(candidate, VCP_AUDIO_VOLUME,
                                             &current, &maximum) && maximum > 0) {
                    result = candidate;
                    IOObjectRelease(entry);
                    break;
                }
                CFRelease(candidate);
            }
        }
        IOObjectRelease(entry);
    }
    IOObjectRelease(iterator);
    return result;
}

static bool ddc_write_vcp(UInt8 command, UInt16 value) {
    if (!gDDCService) return false;
    const UInt8 chipAddress = 0x37;
    const UInt8 dataAddress = 0x51;
    UInt8 packet[7] = {
        0x84, 0x03, command,
        (UInt8)(value >> 8), (UInt8)(value & 0xff), 0, 0
    };
    // MCCS host write packet: length byte, payload length, opcode/value, checksum.
    // The sixth byte is unused in the common Apple IOAV transport shape.
    packet[5] = ddc_checksum((chipAddress << 1) ^ dataAddress, packet, 5);
    const UInt32 packetLength = 6;

    IOReturn lastResult = kIOReturnError;
    for (int serviceGeneration = 0; serviceGeneration < 2; ++serviceGeneration) {
        for (int attempt = 0; attempt < 5; ++attempt) {
            bool success = false;
            for (int cycle = 0; cycle < 2; ++cycle) {
                usleep(10000);
                lastResult = IOAVServiceWriteI2C(gDDCService, chipAddress, dataAddress,
                                                 packet, packetLength);
                success = lastResult == kIOReturnSuccess;
            }
            if (success) return true;
            usleep(20000);
        }

        // Selecting a different Core Audio endpoint can recreate the display service.
        // Reacquire it once before declaring the DDC write unavailable.
        if (serviceGeneration == 0) {
            IOAVServiceRef refreshed = create_volume_ddc_service();
            if (refreshed) {
                CFRelease(gDDCService);
                gDDCService = refreshed;
            }
        }
    }
    fprintf(stderr, "DDC write failed: VCP 0x%02x value %u, IOReturn 0x%08x.\n",
            command, value, lastResult);
    return false;
}

static bool ddc_read_vcp_for_service(IOAVServiceRef service, UInt8 command,
                                     UInt16 *current, UInt16 *maximum) {
    if (!service || !current || !maximum) return false;
    const UInt8 chipAddress = 0x37;
    UInt8 request[4] = {0x82, 0x01, command, 0};
    request[3] = ddc_checksum(chipAddress << 1, request, 3);

    for (int attempt = 0; attempt < 5; ++attempt) {
        usleep(10000);
        if (IOAVServiceWriteI2C(service, chipAddress, 0x51, request,
                                sizeof(request)) != kIOReturnSuccess) {
            continue;
        }
        usleep(50000);
        UInt8 reply[11] = {0};
        if (IOAVServiceReadI2C(service, chipAddress, 0, reply,
                               sizeof(reply)) == kIOReturnSuccess &&
            ddc_checksum(0x50, reply, 10) == reply[10] &&
            reply[2] == 0x02 && reply[3] == 0x00 && reply[4] == command) {
            *maximum = ((UInt16)reply[6] << 8) | reply[7];
            *current = ((UInt16)reply[8] << 8) | reply[9];
            return true;
        }
        usleep(20000);
    }
    return false;
}

static bool ddc_read_vcp(UInt8 command, UInt16 *current, UInt16 *maximum) {
    return ddc_read_vcp_for_service(gDDCService, command, current, maximum);
}

static bool read_proxy_volume(Float32 *volume) {
    AudioObjectPropertyAddress address = {
        kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = sizeof(*volume);
    return AudioObjectGetPropertyData(gProxyDevice, &address, 0, NULL,
                                      &size, volume) == noErr;
}

static bool set_proxy_volume(Float32 volume) {
    AudioObjectPropertyAddress address = {
        kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    return AudioObjectSetPropertyData(gProxyDevice, &address, 0, NULL,
                                      sizeof(volume), &volume) == noErr;
}

static bool read_proxy_mute(UInt32 *mute) {
    AudioObjectPropertyAddress address = {
        kAudioDevicePropertyMute,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = sizeof(*mute);
    return AudioObjectGetPropertyData(gProxyDevice, &address, 0, NULL,
                                      &size, mute) == noErr;
}

static OSStatus volume_property_changed(AudioObjectID objectID, UInt32 count,
                                        const AudioObjectPropertyAddress addresses[],
                                        void *clientData) {
    (void)objectID;
    (void)count;
    (void)addresses;
    (void)clientData;
    atomic_store(&gVolumeDirty, true);
    return noErr;
}

static void sync_monitor_volume(void) {
    Float32 volume = 0.0f;
    UInt32 mute = 0;
    if (!read_proxy_volume(&volume)) return;
    (void)read_proxy_mute(&mute);
    UInt16 monitorVolume = (UInt16)(volume * (Float32)gMonitorVolumeMaximum + 0.5f);
    if (monitorVolume > gMonitorVolumeMaximum) monitorVolume = gMonitorVolumeMaximum;
    bool success;
    if (mute || monitorVolume == 0) {
        success = gMonitorSupportsMuteVCP && ddc_write_vcp(VCP_AUDIO_MUTE, 1);
        // Volume zero is a fallback for monitors that omit the mute VCP code.
        success = ddc_write_vcp(VCP_AUDIO_VOLUME, 0) || success;
    } else {
        success = gMonitorSupportsMuteVCP && ddc_write_vcp(VCP_AUDIO_MUTE, 2);
        success = ddc_write_vcp(VCP_AUDIO_VOLUME, monitorVolume) || success;
    }
    if (!success) {
        fprintf(stderr, "DDC/CI volume update failed; check that DDC/CI is enabled on the monitor.\n");
    }
}

static bool audio_bridge_is_available(void) {
    AudioObjectPropertyAddress address = {
        MMV_AUDIO_BRIDGE_PROPERTY,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    return AudioObjectHasProperty(gProxyDevice, &address);
}

static bool read_audio_bridge(Float32 *samples, UInt32 frameCount) {
    AudioObjectPropertyAddress address = {
        MMV_AUDIO_BRIDGE_PROPERTY,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 requestedBytes = frameCount * BYTES_PER_FRAME;
    CFPropertyListRef propertyValue = NULL;
    UInt32 returnedBytes = sizeof(propertyValue);
    OSStatus status = AudioObjectGetPropertyData(gProxyDevice, &address, 0, NULL,
                                                  &returnedBytes, &propertyValue);
    UInt32 copiedBytes = 0;
    if (status == noErr && returnedBytes == sizeof(propertyValue) && propertyValue &&
        CFGetTypeID(propertyValue) == CFDataGetTypeID()) {
        CFDataRef data = (CFDataRef)propertyValue;
        CFIndex length = CFDataGetLength(data);
        if (length > 0) {
            copiedBytes = (UInt32)(length < requestedBytes ? length : requestedBytes);
            CFDataGetBytes(data, CFRangeMake(0, copiedBytes), (UInt8 *)samples);
        }
    }
    if (propertyValue) CFRelease(propertyValue);
    if (copiedBytes < requestedBytes)
        memset((UInt8 *)samples + copiedBytes, 0, requestedBytes - copiedBytes);
    UInt32 sampleCount = copiedBytes / sizeof(Float32);
    for (UInt32 i = 0; i < sampleCount; ++i) {
        if (samples[i] > 0.000001f || samples[i] < -0.000001f) return true;
    }
    return false;
}

static void output_queue_callback(void *userData, AudioQueueRef queue,
                                  AudioQueueBufferRef buffer) {
    (void)userData;
    atomic_fetch_add_explicit(&gOutputCallbackCount, 1, memory_order_relaxed);
    UInt32 frameCount = buffer->mAudioDataBytesCapacity / BYTES_PER_FRAME;
    bool nonSilent = read_audio_bridge((Float32 *)buffer->mAudioData, frameCount);
    buffer->mAudioDataByteSize = frameCount * BYTES_PER_FRAME;
    OSStatus status = AudioQueueEnqueueBuffer(queue, buffer, 0, NULL);
    if (status == noErr && nonSilent) {
        atomic_store_explicit(&gAudioPathConfirmed, true, memory_order_release);
    } else if (status != noErr) {
        atomic_store_explicit(&gOutputQueueError, status, memory_order_release);
    }
}

static bool configure_audio_queues(void) {
    CFStringRef targetUID = copy_device_string(gTargetDevice, kAudioDevicePropertyDeviceUID);
    if (!targetUID || !audio_bridge_is_available()) {
        if (targetUID) CFRelease(targetUID);
        fprintf(stderr, "The HAL audio bridge property is unavailable. Restart Core Audio and try again.\n");
        return false;
    }

    AudioStreamBasicDescription format = {0};
    format.mSampleRate = 48000.0;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked |
                          kAudioFormatFlagsNativeEndian;
    format.mBytesPerPacket = BYTES_PER_FRAME;
    format.mFramesPerPacket = 1;
    format.mBytesPerFrame = BYTES_PER_FRAME;
    format.mChannelsPerFrame = 2;
    format.mBitsPerChannel = 32;

    OSStatus status = AudioQueueNewOutput(&format, output_queue_callback, NULL, NULL,
                                          kCFRunLoopCommonModes, 0, &gOutputQueue);
    if (status == noErr) {
        status = AudioQueueSetProperty(gOutputQueue, kAudioQueueProperty_CurrentDevice,
                                       &targetUID, sizeof(targetUID));
    }
    if (status != noErr) {
        print_osstatus("create monitor output queue", status);
        CFRelease(targetUID);
        return false;
    }

    const UInt32 bufferBytes = BUFFER_FRAMES * BYTES_PER_FRAME;
    for (int i = 0; i < OUTPUT_BUFFER_COUNT; ++i) {
        AudioQueueBufferRef buffer = NULL;
        status = AudioQueueAllocateBuffer(gOutputQueue, bufferBytes, &buffer);
        if (status != noErr) {
            print_osstatus("allocate output buffer", status);
            CFRelease(targetUID);
            return false;
        }
        memset(buffer->mAudioData, 0, bufferBytes);
        buffer->mAudioDataByteSize = bufferBytes;
        status = AudioQueueEnqueueBuffer(gOutputQueue, buffer, 0, NULL);
        if (status != noErr) {
            print_osstatus("prime monitor output buffer", status);
            CFRelease(targetUID);
            return false;
        }
    }

    CFRelease(targetUID);
    status = AudioQueueStart(gOutputQueue, NULL);
    if (status != noErr) {
        print_osstatus("start audio routing", status);
        return false;
    }
    return true;
}

static void stop_audio_queues(void) {
    if (gOutputQueue) {
        AudioQueueStop(gOutputQueue, true);
        AudioQueueDispose(gOutputQueue, true);
        gOutputQueue = NULL;
    }
}

static void release_ddc_service(void) {
    if (gDDCService) {
        CFRelease(gDDCService);
        gDDCService = NULL;
    }
}

static void deactivate_route(bool removeProxy) {
    if (gProxyDevice != kAudioObjectUnknown) {
        AudioObjectRemovePropertyListener(gProxyDevice, &kProxyVolumeAddress,
                                          volume_property_changed, NULL);
        AudioObjectRemovePropertyListener(gProxyDevice, &kProxyMuteAddress,
                                          volume_property_changed, NULL);
    }
    stop_audio_queues();

    if (gProxyDevice != kAudioObjectUnknown &&
        default_output_device() == gProxyDevice &&
        is_monitor_audio_device(gTargetDevice)) {
        (void)set_default_device(gTargetDevice);
    }

    release_ddc_service();
    if (removeProxy) remove_proxy_safely();
    gProxyDevice = kAudioObjectUnknown;
    gTargetDevice = kAudioObjectUnknown;
    gMonitorVolumeMaximum = 100;
    gMonitorSupportsMuteVCP = false;
    atomic_store_explicit(&gVolumeDirty, true, memory_order_release);
    atomic_store_explicit(&gAudioPathConfirmed, false, memory_order_release);
    atomic_store_explicit(&gOutputQueueError, noErr, memory_order_release);
    atomic_store_explicit(&gOutputCallbackCount, 0, memory_order_release);
}

static bool activate_route(AudioObjectID targetDevice) {
    gTargetDevice = targetDevice;
    if (!set_proxy_available(true)) goto Failed;
    gProxyDevice = wait_for_proxy_device();
    if (gProxyDevice == kAudioObjectUnknown) {
        fprintf(stderr, "The controlled monitor output did not appear after it was published.\n");
        goto Failed;
    }

    CFStringRef targetName = copy_device_string(gTargetDevice, kAudioObjectPropertyName);
    if (targetName) {
        CFStringRef friendlyName = copy_friendly_monitor_name(targetName);
        (void)set_proxy_name(friendlyName ? friendlyName : targetName);
        if (friendlyName) CFRelease(friendlyName);
        char name[256] = {0};
        if (CFStringGetCString(targetName, name, sizeof(name), kCFStringEncodingUTF8)) {
            fprintf(stderr, "Detected monitor audio output: %s.\n", name);
        }
        CFRelease(targetName);
    }

    gDDCService = create_volume_ddc_service();
    if (!gDDCService) {
        fprintf(stderr, "No external display with DDC/CI speaker-volume support was detected.\n");
        goto Failed;
    }

    UInt16 current = 0, maximum = 0;
    if (ddc_read_vcp(VCP_AUDIO_VOLUME, &current, &maximum) && maximum > 0) {
        gMonitorVolumeMaximum = maximum;
        Float32 initial = (Float32)current / (Float32)maximum;
        if (initial > 1.0f) initial = 1.0f;
        (void)set_proxy_volume(initial);
    }
    UInt16 muteCurrent = 0, muteMaximum = 0;
    gMonitorSupportsMuteVCP = ddc_read_vcp(VCP_AUDIO_MUTE, &muteCurrent, &muteMaximum) &&
                              (muteCurrent == 1 || muteCurrent == 2);

    if (AudioObjectAddPropertyListener(gProxyDevice, &kProxyVolumeAddress,
                                       volume_property_changed, NULL) != noErr ||
        AudioObjectAddPropertyListener(gProxyDevice, &kProxyMuteAddress,
                                       volume_property_changed, NULL) != noErr) {
        fprintf(stderr, "Could not observe the controlled output's volume controls.\n");
        goto Failed;
    }

    atomic_store_explicit(&gOutputCallbackCount, 0, memory_order_release);
    if (!configure_audio_queues()) goto Failed;
    if (!set_default_device(gProxyDevice)) goto Failed;

    // Selecting the proxy can recreate the display's DDC service. Always use a
    // fresh service for the newly connected monitor.
    IOAVServiceRef refreshedDDCService = create_volume_ddc_service();
    if (refreshedDDCService) {
        release_ddc_service();
        gDDCService = refreshedDDCService;
        if (ddc_read_vcp(VCP_AUDIO_VOLUME, &current, &maximum) && maximum > 0) {
            gMonitorVolumeMaximum = maximum;
        }
    }

    atomic_store_explicit(&gVolumeDirty, true, memory_order_release);
    atomic_store_explicit(&gAudioPathConfirmed, false, memory_order_release);
    atomic_store_explicit(&gOutputQueueError, noErr, memory_order_release);
    fprintf(stderr, "MacMonitorVolume active: native macOS volume now controls the detected monitor.\n");
    return true;

Failed:
    deactivate_route(true);
    return false;
}

static void handle_signal(int signalNumber) {
    (void)signalNumber;
    gShouldStop = 1;
}

static int probe_ddc(bool testWrite) {
    gDDCService = create_volume_ddc_service();
    if (!gDDCService) {
        fprintf(stderr, "No external Apple Silicon DDC service found.\n");
        return 1;
    }
    UInt16 current = 0, maximum = 0;
    if (!ddc_read_vcp(VCP_AUDIO_VOLUME, &current, &maximum)) {
        fprintf(stderr, "Monitor volume VCP read failed.\n");
        if (gDDCService) CFRelease(gDDCService);
        return 1;
    }
    printf("DDC volume: %u / %u\n", current, maximum);
    UInt16 muteCurrent = 0, muteMaximum = 0;
    if (ddc_read_vcp(VCP_AUDIO_MUTE, &muteCurrent, &muteMaximum) &&
        (muteCurrent == 1 || muteCurrent == 2)) {
        printf("DDC mute: %u / %u (%s)\n", muteCurrent, muteMaximum,
               muteCurrent == 1 ? "muted" : "unmuted");
    } else {
        printf("DDC mute: not reported; volume-zero fallback will be used.\n");
    }
    if (testWrite) {
        if (!ddc_write_vcp(VCP_AUDIO_VOLUME, current)) {
            fprintf(stderr, "DDC same-value write test failed.\n");
            if (gDDCService) CFRelease(gDDCService);
            return 1;
        }
        printf("DDC same-value write succeeded (%u).\n", current);
    }
    if (gDDCService) CFRelease(gDDCService);
    return 0;
}

static int probe_audio_bridge(void) {
    int result = 1;
    gBoxObject = audio_box_for_uid(BOX_UID);
    if (gBoxObject == kAudioObjectUnknown) {
        gBoxObject = audio_box_for_uid(LEGACY_BOX_UID);
    }
    if (gBoxObject == kAudioObjectUnknown || !set_proxy_available(true)) {
        fprintf(stderr, "MacMonitorVolume audio box is unavailable.\n");
        return 1;
    }
    gProxyDevice = wait_for_proxy_device();
    if (gProxyDevice == kAudioObjectUnknown) {
        fprintf(stderr, "MacMonitorVolume audio device is unavailable.\n");
        goto Done;
    }
    if (!audio_bridge_is_available()) {
        fprintf(stderr, "MacMonitorVolume audio bridge property is unavailable.\n");
        goto Done;
    }
    Float32 samples[MMV_AUDIO_TRANSFER_FRAMES * MMV_AUDIO_CHANNELS] = {0};
    AudioObjectPropertyAddress address = {
        MMV_AUDIO_BRIDGE_PROPERTY,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    CFPropertyListRef propertyValue = NULL;
    UInt32 size = sizeof(propertyValue);
    OSStatus status = AudioObjectGetPropertyData(gProxyDevice, &address, 0, NULL,
                                                  &size, &propertyValue);
    bool valid = status == noErr && size == sizeof(propertyValue) && propertyValue &&
                 CFGetTypeID(propertyValue) == CFDataGetTypeID() &&
                 CFDataGetLength((CFDataRef)propertyValue) == sizeof(samples);
    if (propertyValue) CFRelease(propertyValue);
    if (!valid) {
        print_osstatus("read HAL audio bridge", status);
        goto Done;
    }
    printf("Core Audio bridge is available (%zu-byte transfer).\n", sizeof(samples));
    result = 0;

Done:
    remove_proxy_safely();
    gProxyDevice = kAudioObjectUnknown;
    return result;
}

int main(int argc, const char *argv[]) {
    if (argc > 1 && strcmp(argv[1], "--probe-ddc") == 0) return probe_ddc(false);
    if (argc > 1 && strcmp(argv[1], "--probe-ddc-write") == 0) return probe_ddc(true);
    if (argc > 1 && strcmp(argv[1], "--probe-audio-bridge") == 0) return probe_audio_bridge();

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    gBoxObject = audio_box_for_uid(BOX_UID);
    if (gBoxObject == kAudioObjectUnknown) {
        gBoxObject = audio_box_for_uid(LEGACY_BOX_UID);
    }
    if (gBoxObject == kAudioObjectUnknown) {
        fprintf(stderr, "MacMonitorVolume audio box is unavailable; install the HAL driver and restart Core Audio.\n");
        return 2;
    }
    // Clear any stale output left by a previous helper or monitor connection.
    remove_proxy_safely();

    bool waitingReported = false;
    bool reportedAudioPath = false;
    int retryTicks = 0;
    int stalledQueueTicks = 0;
    uint_fast64_t lastCallbackCount = 0;

    while (!gShouldStop) {
        if (gTargetDevice == kAudioObjectUnknown) {
            AudioObjectID target = find_monitor_audio_device();
            if (target == kAudioObjectUnknown) {
                if (!waitingReported) {
                    fprintf(stderr, "No compatible monitor audio output is connected; controlled output removed.\n");
                    waitingReported = true;
                }
            } else if (retryTicks > 0) {
                --retryTicks;
            } else if (activate_route(target)) {
                waitingReported = false;
                reportedAudioPath = false;
                stalledQueueTicks = 0;
                lastCallbackCount = atomic_load_explicit(&gOutputCallbackCount,
                                                         memory_order_acquire);
            } else {
                fprintf(stderr, "Monitor route is not ready; retrying.\n");
                retryTicks = 20;
            }
        } else if (!is_monitor_audio_device(gTargetDevice)) {
            fprintf(stderr, "Monitor disconnected; stopping audio route and removing controlled output.\n");
            deactivate_route(true);
            waitingReported = false;
            reportedAudioPath = false;
            retryTicks = 0;
            stalledQueueTicks = 0;
            lastCallbackCount = 0;
        } else {
            if (atomic_exchange_explicit(&gVolumeDirty, false, memory_order_acq_rel)) {
                sync_monitor_volume();
            }
            if (!reportedAudioPath && atomic_load_explicit(&gAudioPathConfirmed,
                                                            memory_order_acquire)) {
                fprintf(stderr, "Audio path confirmed: non-silent samples were submitted to the detected monitor output.\n");
                reportedAudioPath = true;
            }

            OSStatus queueError = atomic_exchange_explicit(&gOutputQueueError, noErr,
                                                            memory_order_acq_rel);
            uint_fast64_t callbackCount = atomic_load_explicit(&gOutputCallbackCount,
                                                               memory_order_acquire);
            stalledQueueTicks = callbackCount == lastCallbackCount
                ? stalledQueueTicks + 1 : 0;
            lastCallbackCount = callbackCount;
            if (queueError != noErr || stalledQueueTicks >= 20) {
                if (queueError != noErr) {
                    print_osstatus("route monitor audio", queueError);
                } else {
                    fprintf(stderr, "Monitor audio queue stopped responding; rebuilding route.\n");
                }
                deactivate_route(true);
                reportedAudioPath = false;
                retryTicks = 5;
                stalledQueueTicks = 0;
                lastCallbackCount = 0;
            }
        }
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, true);
    }

    deactivate_route(true);
    return 0;
}
