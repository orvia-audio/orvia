// Use one enumerator per scan. Read the endpoint label and adapter together
// so a localized or user-edited name does not change cable classification.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include "audio.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>

// The SDK exposes these UUIDs through __uuidof only in C++.
DEFINE_GUID(CLSID_MMDeviceEnumerator,0xbcde0395,0xe52f,0x467c,0x8e,0x3d,0xc4,0x57,0x92,0x91,0x69,0x2e);
DEFINE_GUID(IID_IMMDeviceEnumerator,0xa95664d2,0x9614,0x4f35,0xa7,0x46,0xde,0x8d,0xb6,0x36,0x17,0xe6);

static int property(IPropertyStore *props, const PROPERTYKEY *key, char *out, int size) {
    PROPVARIANT value = {0};
    int count = 0;
    if (SUCCEEDED(IPropertyStore_GetValue(props,key,&value)) &&
        value.vt == VT_LPWSTR && value.pwszVal) {
        count = WideCharToMultiByte(CP_UTF8,0,value.pwszVal,-1,out,size,NULL,NULL);
    }
    PropVariantClear(&value);
    if (count <= 1) out[0] = 0;
    return count > 1;
}

static void describe(Endpoints *list, IMMDevice *device, int input, const WCHAR *preferred) {
    WCHAR *id = NULL;
    if (FAILED(IMMDevice_GetId(device,&id))) return;
    IPropertyStore *props;
    if (SUCCEEDED(IMMDevice_OpenPropertyStore(device,STGM_READ,&props))) {
        Endpoint *item = audio_add(list,input,preferred && !wcscmp(preferred,id));
        if (item) {
            if (!WideCharToMultiByte(CP_UTF8,0,id,-1,item->id,sizeof(item->id),NULL,NULL) ||
                (!property(props,&PKEY_Device_FriendlyName,item->name,sizeof(item->name)) &&
                 !property(props,&PKEY_Device_DeviceDesc,item->name,sizeof(item->name)))) {
                --list->count;
            } else {
                property(props,&PKEY_DeviceInterface_FriendlyName,item->driver,sizeof(item->driver));
            }
        }
        IPropertyStore_Release(props);
    }
    CoTaskMemFree(id);
}

static int scan(Endpoints *list, IMMDeviceEnumerator *devices, EDataFlow flow) {
    IMMDeviceCollection *all;
    if (FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(devices,flow,DEVICE_STATE_ACTIVE,&all))) return 0;
    WCHAR *preferred = NULL;
    IMMDevice *device;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices,flow,eConsole,&device))) {
        IMMDevice_GetId(device,&preferred);
        IMMDevice_Release(device);
    }
    UINT count = 0;
    HRESULT result = IMMDeviceCollection_GetCount(all,&count);
    for (UINT i = 0; i < count && !list->failed; ++i) {
        if (FAILED(IMMDeviceCollection_Item(all,i,&device))) continue;
        describe(list,device,flow == eCapture,preferred);
        IMMDevice_Release(device);
    }
    CoTaskMemFree(preferred);
    IMMDeviceCollection_Release(all);
    return SUCCEEDED(result);
}

// A disconnected route retries once a second. Avoid opening every endpoint
// property store if Windows can already confirm the selected cable is gone.
static int missing_output(IMMDeviceEnumerator *devices, const char *id) {
    if (!id || !id[0]) return 0;
    WCHAR wide[1024];
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,id,-1,wide,1024)) return 0;
    IMMDevice *device;
    HRESULT result = IMMDeviceEnumerator_GetDevice(devices,wide,&device);
    if (FAILED(result)) return result == E_NOTFOUND;
    DWORD state = 0;
    result = IMMDevice_GetState(device,&state);
    IMMDevice_Release(device);
    return SUCCEEDED(result) && !(state & DEVICE_STATE_ACTIVE);
}

int audio_discover(Endpoints *list, const char *required_output) {
    HRESULT init = CoInitializeEx(NULL,COINIT_MULTITHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) return 0;
    int ok = 0;
    IMMDeviceEnumerator *devices;
    if (SUCCEEDED(CoCreateInstance(&CLSID_MMDeviceEnumerator,NULL,CLSCTX_INPROC_SERVER,
                                    &IID_IMMDeviceEnumerator,(void **)&devices))) {
        ok = missing_output(devices,required_output) ||
             (scan(list,devices,eRender) && scan(list,devices,eCapture));
        IMMDeviceEnumerator_Release(devices);
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}
