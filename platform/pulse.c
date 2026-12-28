// Native PipeWire-Pulse client. All server waits have a deadline, including
// default-device queries, so stopping the engine never needs a server reply.
#include "audio.h"
#include <pulse/pulseaudio.h>
#include <stdio.h>

typedef struct {
    pa_threaded_mainloop *loop;
    pa_context *context;
    pa_stream *stream;
    int started;
    char source[1024], sink[1024];
} Pulse;

static void close_server(Pulse *p) {
    if (p->started) pa_threaded_mainloop_stop(p->loop);
    if (p->stream) {
        pa_stream_disconnect(p->stream);
        pa_stream_unref(p->stream);
    }
    if (p->context) {
        pa_context_disconnect(p->context);
        pa_context_unref(p->context);
    }
    if (p->loop) pa_threaded_mainloop_free(p->loop);
}

static int wait_ready(Pulse *p, pa_operation *op, int query) {
    if (query && !op) return 0;
    uint64_t end=audio_ticks()+1000;
    int ok=0;
    while (audio_ticks()<end) {
        pa_context_state_t state=pa_context_get_state(p->context);
        if (!PA_CONTEXT_IS_GOOD(state)) break;
        if (p->stream) {
            pa_stream_state_t channel=pa_stream_get_state(p->stream);
            if (!PA_STREAM_IS_GOOD(channel)) break;
            ok=channel==PA_STREAM_READY;
        } else if (op) {
            pa_operation_state_t status=pa_operation_get_state(op);
            if (status==PA_OPERATION_CANCELLED) break;
            ok=status==PA_OPERATION_DONE;
        } else ok=state==PA_CONTEXT_READY;
        if (ok) break;
        pa_threaded_mainloop_unlock(p->loop);
        audio_wait_ms(2);
        pa_threaded_mainloop_lock(p->loop);
    }
    if (op) {
        if (!ok) pa_operation_cancel(op);
        pa_operation_unref(op);
    }
    return ok;
}

// On success returns with the loop locked.
static int connect_server(Pulse *p) {
    p->loop=pa_threaded_mainloop_new();
    if (!p->loop) return 0;
    p->context=pa_context_new(pa_threaded_mainloop_get_api(p->loop),"Orvia");
    if (!p->context || pa_threaded_mainloop_start(p->loop)<0) return 0;
    p->started=1;
    pa_threaded_mainloop_lock(p->loop);
    if (pa_context_connect(p->context,NULL,PA_CONTEXT_NOAUTOSPAWN,NULL)<0 ||
        !wait_ready(p,NULL,0)) {
        pa_threaded_mainloop_unlock(p->loop);
        return 0;
    }
    return 1;
}

static void server(pa_context *c, const pa_server_info *info, void *ptr) {
    (void)c;
    Pulse *p=ptr;
    if (!info) return;
    if (info->default_source_name) snprintf(p->source,sizeof(p->source),"%s",info->default_source_name);
    if (info->default_sink_name) snprintf(p->sink,sizeof(p->sink),"%s",info->default_sink_name);
}

static void add(Endpoints *list, int input, const char *id, const char *name) {
    if (!id || !id[0] || strlen(id)>=sizeof(((Endpoint*)0)->id)) return;
    Endpoint *item=audio_add(list,input,0);
    if (item) {
        strcpy(item->id,id);
        snprintf(item->name,sizeof(item->name),"%s",name ? name : id);
    }
}

static void sink(pa_context *c, const pa_sink_info *info, int end, void *list) {
    (void)c;
    if (end<0) ((Endpoints*)list)->failed=1;
    if (!end && info) add(list,0,info->name,info->description);
}

static void source(pa_context *c, const pa_source_info *info, int end, void *list) {
    (void)c;
    if (end<0) ((Endpoints*)list)->failed=1;
    if (!end && info) add(list,1,info->name,info->description);
}

int audio_discover(Endpoints *list, const char *required_output) {
    (void)required_output;
    Pulse p={0};
    int ok=connect_server(&p);
    if (ok) {
        ok=wait_ready(&p,pa_context_get_server_info(p.context,server,&p),1) &&
           wait_ready(&p,pa_context_get_source_info_list(p.context,source,list),1) &&
           wait_ready(&p,pa_context_get_sink_info_list(p.context,sink,list),1);
        if (ok) {
            for (size_t i=0;i<list->count;++i) {
                Endpoint *e=&list->items[i];
                e->preferred=!strcmp(e->id,e->input?p.source:p.sink);
            }
        }
        pa_threaded_mainloop_unlock(p.loop);
    }
    close_server(&p);
    return ok;
}

static void changed(pa_stream *stream, void *userdata) {
    Stream *s=userdata;
    if (!PA_STREAM_IS_GOOD(pa_stream_get_state(stream))) atomic_store(&s->failed,true);
}

static void playback(pa_stream *stream, size_t len, void *userdata) {
    Stream *s=userdata;
    while (len>=sizeof(Frame)) {
        void *out=NULL;
        size_t n=len;
        if (pa_stream_begin_write(stream,&out,&n)<0) { atomic_store(&s->failed,true); return; }
        if (!out || !n || n>len || n%sizeof(Frame)) {
            pa_stream_cancel_write(stream);
            atomic_store(&s->failed,true);
            return;
        }
        audio_playback(s,out,n/sizeof(Frame),2);
        if (pa_stream_write(stream,out,n,NULL,0,PA_SEEK_RELATIVE)<0) { atomic_store(&s->failed,true); return; }
        len-=n;
    }
}

static void capture(pa_stream *stream, size_t len, void *userdata) {
    Stream *s=userdata;
    while (len) {
        const void *in=NULL;
        size_t n=0;
        if (pa_stream_peek(stream,&in,&n)<0) { atomic_store(&s->failed,true); return; }
        if (!n) return;
        audio_capture(s,in,n/sizeof(Frame),2);
        if (pa_stream_drop(stream)<0) { atomic_store(&s->failed,true); return; }
        len = n<len ? len-n : 0;
    }
}

int audio_start(Stream *s, const char *id) {
    Pulse *p=calloc(1,sizeof(*p));
    if (!p) return 0;
    s->backend=p;
    if (!connect_server(p)) return 0;
    const pa_sample_spec spec={PA_SAMPLE_FLOAT32NE,48000,2};
    // Two callbacks per 10 ms processing block. Keep the full drift
    // reserve in the live queue and target 20 ms in the sound server.
    const uint32_t period=240*sizeof(Frame);
    const pa_buffer_attr attr={.maxlength=UINT32_MAX,.tlength=4*period,.prebuf=UINT32_MAX,
                               .minreq=period,.fragsize=period};
    const pa_stream_flags_t flags=PA_STREAM_DONT_MOVE|PA_STREAM_ADJUST_LATENCY;
    p->stream=pa_stream_new(p->context,s->input?"Orvia capture":"Orvia playback",&spec,NULL);
    int result=-1;
    if (p->stream) {
        pa_stream_set_state_callback(p->stream,changed,s);
        if (s->input) {
            pa_stream_set_read_callback(p->stream,capture,s);
            result=pa_stream_connect_record(p->stream,id,&attr,flags);
        } else {
            pa_stream_set_write_callback(p->stream,playback,s);
            result=pa_stream_connect_playback(p->stream,id,&attr,flags,NULL,NULL);
        }
    }
    int ok=result==0 && wait_ready(p,NULL,0);
    const char *actual=ok ? pa_stream_get_device_name(p->stream) : NULL;
    ok=actual && !strcmp(id,actual);
    pa_threaded_mainloop_unlock(p->loop);
    return ok;
}

void audio_stop(Stream *s) {
    close_server(s->backend);
    free(s->backend);
}
