// Miniaudio 0.11.26 is pinned by tools/prepare.py. Use only the native
// backend, with explicit IDs. Never allow a null-device or speaker fallback.
#include "audio.h"
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#ifdef _WIN32
#define MA_ENABLE_WASAPI
#else
#define MA_ENABLE_COREAUDIO
#endif
#define MINIAUDIO_IMPLEMENTATION
#include "vendor/miniaudio.h"
#if defined(__APPLE__) && !defined(ORVIA_PRESERVE_COREAUDIO_PERIOD)
#error "Run python3 tools/prepare.py to prepare the macOS audio backend"
#endif

#ifndef _WIN32
int audio_discover(Endpoints *list, const char *required_output) {
    (void)required_output;
    ma_context ctx;
    if (ma_context_init(NULL,0,NULL,&ctx)!=MA_SUCCESS) return 0;
    ma_device_info *devices[2];
    ma_uint32 counts[2];
    ma_result result=ma_context_get_devices(&ctx,&devices[0],&counts[0],&devices[1],&counts[1]);
    if (result==MA_SUCCESS) {
        for (int input=0;input<2;++input) {
            for (ma_uint32 i=0;i<counts[input];++i) {
                const ma_device_info *info=&devices[input][i];
                Endpoint *item=audio_add(list,input,info->isDefault);
                if (!item) break;
                snprintf(item->name,sizeof(item->name),"%s",info->name);
                snprintf(item->id,sizeof(item->id),"%s",info->id.coreaudio);
            }
        }
    }
    ma_context_uninit(&ctx);
    return result==MA_SUCCESS;
}
#endif

static void callback(ma_device *device, void *out, const void *in, ma_uint32 frames) {
    Stream *s=device->pUserData;
    if (s->input) audio_capture(s,in,frames,device->capture.channels);
    else audio_playback(s,out,frames,device->playback.channels);
}

static void changed(const ma_device_notification *n) {
    Stream *s=n->pDevice->pUserData;
    if (n->type==ma_device_notification_type_stopped ||
        n->type==ma_device_notification_type_interruption_began ||
        n->type==ma_device_notification_type_rerouted) atomic_store(&s->failed,true);
}

int audio_start(Stream *s, const char *name) {
    ma_device_id id={0};
#ifdef _WIN32
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,id.wasapi,64)) return 0;
#else
    if (strlen(name)>=sizeof(id.coreaudio)) return 0;
    strcpy(id.coreaudio,name);
#endif
    ma_device_config config=ma_device_config_init(s->input ? ma_device_type_capture : ma_device_type_playback);
    config.sampleRate=48000;
    config.noFixedSizedCallback=MA_TRUE;
#ifdef _WIN32
    config.periodSizeInFrames=480;
    config.wasapi.noAutoStreamRouting=MA_TRUE;
#endif
    // Leave channel counts at zero to expose native device lanes to audio.c.
    config.dataCallback=callback;
    config.notificationCallback=changed;
    config.pUserData=s;
    if (s->input) {
        config.capture.pDeviceID=&id;
        config.capture.format=ma_format_f32;
    } else {
        config.playback.pDeviceID=&id;
        config.playback.format=ma_format_f32;
    }
    ma_device *device=calloc(1,sizeof(*device));
    if (!device) return 0;
    if (ma_device_init(NULL,&config,device)!=MA_SUCCESS) { free(device); return 0; }
    s->backend=device;
    return ma_device_start(device)==MA_SUCCESS;
}

void audio_stop(Stream *s) {
    ma_device_uninit(s->backend);
    free(s->backend);
}
