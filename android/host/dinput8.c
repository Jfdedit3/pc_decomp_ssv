/* copied from crashday/android/host/dinput8.c 2026-12-05, adapted for split_second_pc */
/* DirectInput 8: the system keyboard and mouse, fed by input.c. */
#include "com.h"
#include "input.h"
#include "ss_pad_labels.h"

static const uint8_t IID_IDirectInput8A[16] = {0x30,0x80,0x79,0xBF,0x3A,0x48,0xA2,0x4D,0xAA,0x99,0x5D,0x64,0xED,0x36,0x97,0x00};
static const uint8_t IID_IDirectInput8W[16] = {0x31,0x80,0x79,0xBF,0x3A,0x48,0xA2,0x4D,0xAA,0x99,0x5D,0x64,0xED,0x36,0x97,0x00};
static const uint8_t IID_IDirectInputDevice8A[16] = {0x80,0x10,0xD4,0x54,0x15,0xDC,0x33,0x48,0xA4,0x1B,0x74,0x8F,0x73,0xA3,0x81,0x79};
static const uint8_t IID_IDirectInputDevice8W[16] = {0x81,0x10,0xD4,0x54,0x15,0xDC,0x33,0x48,0xA4,0x1B,0x74,0x8F,0x73,0xA3,0x81,0x79};
static const uint8_t IID_IUnknown[16] = {0,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
static const uint8_t GUID_SysMouse[16] = {0x60,0x2B,0x1D,0x6F,0xA0,0xD5,0xCF,0x11,0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00};
static const uint8_t GUID_SysKeyboard[16] = {0x61,0x2B,0x1D,0x6F,0xA0,0xD5,0xCF,0x11,0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00};

#define DI_OK 0u
#define DI_NOEFFECT 1u
#define DI_BUFFEROVERFLOW 1u
#define DIERR_NOTACQUIRED 0x8007000Cu
#define DIERR_DEVICENOTREG 0x80040154u
#define DIERR_INVALIDPARAM 0x80070057u
#define DIERR_UNSUPPORTED 0x80004001u

static const uint8_t GUID_Pad[16] = {0x5E,0x04,0x8E,0x02,0,0,0,0,0,0,0x50,0x49,0x44,0x56,0x49,0x44};
static const uint8_t GUID_Pad2[16] = {0x5E,0x04,0x8E,0x02,1,0,0,0,0,0,0x50,0x49,0x44,0x56,0x49,0x44}; /* never enumerated */
enum { DEV_KEYBOARD, DEV_MOUSE, DEV_PAD };
/* Private host interface; no shared input/JNI ABI change. */
extern int void_input_buffered_events(int mouse, void_input_event *out, int max, int peek, int *overflow);

typedef struct {
    void_com_object com;
    int kind;
    int player;              /* pads: 1 = the second pad of the split screen */
    int wide;
    int acquired;
    uint32_t data_size;      /* from SetDataFormat */
    uint32_t buffer_size;    /* DIPROP_BUFFERSIZE */
    int32_t axis_min[8], axis_max[8];
    uint32_t object_count, object_ofs[164], object_src[164], object_width[164];
    uint32_t event;          /* SetEventNotification */
} device_t;

typedef struct { void_com_object com; int wide; } dinput_t;

/* ------------------------------------------------------------ device */
static void_com_class device_class;

COM_METHOD(dev, QueryInterface, 3)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    if (void_guid_equal(ARG(1), IID_IDirectInputDevice8A) || void_guid_equal(ARG(1), IID_IDirectInputDevice8W) ||
        void_guid_equal(ARG(1), IID_IUnknown)) {
        void_com_addref(&d->com);
        MEM32(ARG(2)) = THIS_;
        return 0;
    }
    char g[40];
    void_guid_format(ARG(1), g);
    void_log("[dinput] device QueryInterface(%s): unsupported", g);
    MEM32(ARG(2)) = 0;
    return E_NOINTERFACE_;
}
COM_METHOD(dev, AddRef, 1) { return void_com_addref(&((device_t *)void_com_host(THIS_))->com); }
COM_METHOD(dev, Release, 1) { return void_com_release(&((device_t *)void_com_host(THIS_))->com); }

COM_METHOD(dev, GetCapabilities, 2)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    uint32_t caps = ARG(1);
    uint32_t size = MEM32(caps);
    memset(GPTR(caps + 4), 0, size > 4 ? size - 4 : 0);
    MEM32(caps + 4) = 1;                                   /* DIDC_ATTACHED */
    if (d->kind == DEV_KEYBOARD) { MEM32(caps + 8) = 0x0413u; MEM32(caps + 16) = 128; }
    else if (d->kind == DEV_PAD) { MEM32(caps + 8) = 0x115u; MEM32(caps + 12) = 6; MEM32(caps + 16) = 10; MEM32(caps + 20) = 1; }
    else { MEM32(caps + 8) = 0x0212u; MEM32(caps + 12) = 3; MEM32(caps + 16) = 3; }
    return DI_OK;
}

static int pad_object(device_t *d, uint32_t obj, unsigned i, uint32_t size)
{
    const uint32_t axis_guid[6]={0xA36D02E0,0xA36D02E1,0xA36D02E2,0xA36D02F4,0xA36D02F5,0xA36D02E3};
    const uint8_t tail[12]={0xF3,0xC9,0xCF,0x11,0xBF,0xC7,0x44,0x45,0x53,0x54,0,0};
    if (i>=17 || size<(d->wide?552u:292u) || size>(d->wide?576u:316u) || !void_vm_writable(obj,size)) return 0;
    uint32_t kind=i<6?2:i==6?16:4, instance=i<6?i:i==6?0:i-7;
    memset(GPTR(obj),0,size); MEM32(obj)=size;
    MEM32(obj+4)=i<6?axis_guid[i]:i==6?0xA36D02F2:0xA36D02F0;
    memcpy(GPTR(obj+8),tail,12);
    MEM32(obj+20)=i<6?i*4:i==6?32:48+i-7;
    MEM32(obj+24)=kind|(instance<<8); MEM32(obj+28)=i<6?0x100:0;
    char generic[32];
    snprintf(generic,sizeof generic,i<6?"Axis %u":i==6?"POV %u":"Button %u",instance);
    const char *name=ss_pad_present() ? ss_pad_object_name(i) : generic;
    if(d->wide) void_utf8_to_gw(name,obj+32,260); else void_utf8_to_ga(name,obj+32,260);
    return 1;
}
COM_METHOD(dev, EnumObjects, 4)
{
    device_t *d=(device_t *)void_com_host(THIS_);
    if(d->kind!=DEV_PAD) return DI_OK;
    uint32_t obj=void_galloc(576), filter=ARG(3);
    for(unsigned i=0;i<17;++i) {
        uint32_t kind=i<6?2:i==6?16:4;
        if(filter && !(filter&kind)) continue;
        if (!pad_object(d,obj,i,d->wide?576:316)) break;
        uint32_t args[2]={obj,ARG(2)};
        if(!void_call_guest(ARG(1),2,args,1)) break;
    }
    void_gfree(obj); return DI_OK;
}

COM_METHOD(dev, GetProperty, 3)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    uint32_t guid = ARG(1), header = ARG(2);
    if (guid == 1) { MEM32(header + 16) = d->buffer_size; return DI_OK; }   /* DIPROP_BUFFERSIZE */
    if (guid == 4 && d->kind == DEV_PAD) { unsigned i=(MEM32(header+8)/4)%8; MEM32(header+16)=d->axis_min[i]; MEM32(header+20)=d->axis_max[i]; return DI_OK; }
    if (guid == 2) { MEM32(header + 16) = 0; return DI_OK; }                /* DIPROP_AXISMODE: relative */
    return DIERR_UNSUPPORTED;
}

COM_METHOD(dev, SetProperty, 3)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    uint32_t guid = ARG(1), header = ARG(2);
    if (guid == 4 && d->kind == DEV_PAD) {
        uint32_t how=MEM32(header+12), obj=MEM32(header+8);
        for(unsigned i=0;i<8;++i) if(!how || (how==1 && obj==i*4) || (how==2 && (obj>>8)==i)) {
            d->axis_min[i]=(int32_t)MEM32(header+16); d->axis_max[i]=(int32_t)MEM32(header+20);
        }
    }
    if (guid == 1) d->buffer_size = MEM32(header + 16);
    VLOG("[dinput] SetProperty(%u) = %u", guid, guid < 0x10000u ? MEM32(header + 16) : 0);
    return DI_OK;
}

COM_METHOD(dev, Acquire, 1)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    if (d->acquired) return DI_NOEFFECT;
    d->acquired = 1;
    return DI_OK;
}

COM_METHOD(dev, Unacquire, 1)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    if (!d->acquired) return DI_NOEFFECT;
    d->acquired = 0;
    return DI_OK;
}

COM_METHOD(dev, GetDeviceState, 3)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    uint32_t size = ARG(1), out = ARG(2);
    if (!d->acquired) {
        static int warned;
        if (!warned++) VLOG("[dinput] GetDeviceState without Acquire kind=%d", d->kind);
        return DIERR_NOTACQUIRED;
    }
    if (d->kind == DEV_PAD) {
        if ((size != 80 && size != 272 && size != d->data_size) || !void_vm_writable(out,size)) return DIERR_INVALIDPARAM;
        uint8_t state[272]; void_input_joystick_snapshot(d->player, state);
        for(unsigned i=0;i<8;++i) {
            int32_t v; memcpy(&v,state+4*i,4);
            v=(int32_t)(d->axis_min[i]+((int64_t)v+32767)*(d->axis_max[i]-(int64_t)d->axis_min[i])/65534);
            memcpy(state+4*i,&v,4);
        }
        memset(GPTR(out),0,size);
        if(!d->object_count) memcpy(GPTR(out),state,size<272?size:272);
        else for(unsigned i=0;i<d->object_count;++i)
            if(d->object_ofs[i]+d->object_width[i]<=size)
                memcpy(GPTR(out+d->object_ofs[i]),state+d->object_src[i],d->object_width[i]);
        return DI_OK;
    }
    if (d->kind == DEV_KEYBOARD) {
        uint8_t keys[256];
        void_input_keyboard_snapshot(keys);
        memcpy(GPTR(out), keys, size < 256 ? size : 256);
        return DI_OK;
    }
    int32_t dx, dy, dz;
    uint8_t buttons[8];
    void_input_mouse_snapshot(&dx, &dy, &dz, buttons);
    memset(GPTR(out), 0, size);
    if (size >= 12) { MEM32(out) = (uint32_t)dx; MEM32(out + 4) = (uint32_t)dy; MEM32(out + 8) = (uint32_t)dz; }
    for (uint32_t i = 0; i < 8 && 12 + i < size; ++i) MEM8(out + 12 + i) = buttons[i];
    return DI_OK;
}

COM_METHOD(dev, GetDeviceData, 5)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    uint32_t object_size = ARG(1), out = ARG(2), inout = ARG(3), flags = ARG(4);
    if (!d->acquired) {
        static int warned;
        if (!warned++) VLOG("[dinput] GetDeviceData without Acquire kind=%d", d->kind);
        return DIERR_NOTACQUIRED;
    }
    if(d->kind==DEV_PAD) { MEM32(inout)=0; return DI_OK; }
    uint32_t want = MEM32(inout);
    void_input_event events[256];
    int max = want > 256 ? 256 : (int)want;
    int peek = (flags & 1u) != 0;
    int overflow = 0;
    int n = void_input_buffered_events(d->kind == DEV_MOUSE, out ? events : NULL, max, peek, &overflow);
    if (out) {
        for (int i = 0; i < n; ++i) {
            uint32_t e = out + (uint32_t)i * object_size;
            MEM32(e) = events[i].ofs; MEM32(e + 4) = events[i].data;
            MEM32(e + 8) = events[i].time; MEM32(e + 12) = events[i].seq;
            if (object_size >= 20) MEM32(e + 16) = 0;
        }
    }
    MEM32(inout) = (uint32_t)n;
    return overflow ? DI_BUFFEROVERFLOW : DI_OK;
}

COM_METHOD(dev, SetDataFormat, 2)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    uint32_t fmt=ARG(1);
    if(!void_vm_readable(fmt,24)) return DIERR_INVALIDPARAM;
    uint32_t bytes=MEM32(fmt+12), count=MEM32(fmt+16), stride=MEM32(fmt+4), objects=MEM32(fmt+20);
    if(d->kind==DEV_PAD) {
        if((bytes!=80 && bytes!=272) || count>164 || stride<16 || !void_vm_readable(objects,count*stride)) return DIERR_INVALIDPARAM;
        d->object_count=0;
        for(unsigned i=0;i<count;++i) {
            uint32_t o=objects+i*stride, type=MEM32(o+8), instance=(type>>8)&0xffff, src=0, width=4;
            if(instance==0xffff) { src=MEM32(o+4); width=(type&0x0c)?1:4; if(src+width>272) continue; }
            else if(type&0x0c) { if(instance>=128) continue; src=48+instance; width=1; }
            else if(type&0x10) { if(instance>=4) continue; src=32+instance*4; }
            else if(type&3) {
                if(instance>=32) continue;
                src=instance<8?instance*4:176+(instance-8)*4;
                if(src+4>272) continue;
            } else continue;
            uint32_t ofs=MEM32(o+4); if(ofs+width>bytes) return DIERR_INVALIDPARAM;
            unsigned j=d->object_count++; d->object_ofs[j]=ofs; d->object_src[j]=src; d->object_width[j]=width;
        }
    }
    d->data_size = bytes;
    VLOG("[dinput] SetDataFormat(%s): %u bytes, %u objects", d->kind == DEV_KEYBOARD ? "keyboard" : "mouse",
        d->data_size, MEM32(ARG(1) + 16));
    return DI_OK;
}

COM_METHOD(dev, SetEventNotification, 2) { ((device_t *)void_com_host(THIS_))->event = ARG(1); return DI_OK; }
COM_METHOD(dev, SetCooperativeLevel, 3) { return DI_OK; }
COM_METHOD(dev, GetObjectInfo, 4)
{
    device_t *d=(device_t *)void_com_host(THIS_);
    if (d->kind!=DEV_PAD) return DIERR_UNSUPPORTED;
    uint32_t out=ARG(1), object=ARG(2), how=ARG(3), size;
    if (!void_vm_readable(out,4)) return DIERR_INVALIDPARAM;
    size=MEM32(out);
    if (how==1 && d->object_count) {
        unsigned j;
        for (j=0;j<d->object_count;++j) if (d->object_ofs[j]==object) { object=d->object_src[j]; break; }
        if (j==d->object_count) return DIERR_INVALIDPARAM;
    }
    for (unsigned i=0;i<17;++i) {
        unsigned kind=i<6?2:i==6?16:4, instance=i<6?i:i==6?0:i-7;
        unsigned offset=i<6?i*4:i==6?32:48+i-7;
        if ((how==1 && object==offset) || (how==2 && (object>>8)==instance && (object&kind))) {
            if (!pad_object(d,out,i,size)) return DIERR_INVALIDPARAM;
            if (how==1) MEM32(out+20)=ARG(2);
            return DI_OK;
        }
    }
    return DIERR_INVALIDPARAM;
}

static void fill_instance(uint32_t out, int kind, int wide)
{
    uint32_t size = MEM32(out);
    memset(GPTR(out + 4), 0, size > 4 ? size - 4 : 0);
    const uint8_t *guid = kind == DEV_PAD ? GUID_Pad : kind == DEV_KEYBOARD ? GUID_SysKeyboard : GUID_SysMouse;
    memcpy(GPTR(out + 4), guid, 16);
    memcpy(GPTR(out + 20), guid, 16);
    MEM32(out + 36) = kind == DEV_PAD ? 0x115u : kind == DEV_KEYBOARD ? 0x0413u : 0x0212u;
    const char *name = kind == DEV_PAD ? "Split/Second Virtual Xbox 360 Controller" : kind == DEV_KEYBOARD ? "Keyboard" : "Mouse";
    if (wide) { void_utf8_to_gw(name, out + 40, 260); void_utf8_to_gw(name, out + 560, 260); }
    else { void_utf8_to_ga(name, out + 40, 260); void_utf8_to_ga(name, out + 300, 260); }
}

COM_METHOD(dev, GetDeviceInfo, 2)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    fill_instance(ARG(1), d->kind, d->wide);
    return DI_OK;
}

COM_METHOD(dev, RunControlPanel, 3) { return DI_OK; }
COM_METHOD(dev, Initialize, 4) { return DI_OK; }
COM_METHOD(dev, CreateEffect, 5) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, EnumEffects, 4) { return DI_OK; }
COM_METHOD(dev, GetEffectInfo, 3) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, GetForceFeedbackState, 2) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, SendForceFeedbackCommand, 2) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, EnumCreatedEffectObjects, 4) { return DI_OK; }
COM_METHOD(dev, Escape, 2) { return DIERR_UNSUPPORTED; }
/* The original mouse is acquired only after Poll fails (00A0DCDD, 00A0A130):
 * startup never calls Acquire and the window procedure's Unacquire at
 * 00A10D96 relies on that recovery. Reporting success while unacquired left
 * every GetDeviceData at DIERR_NOTACQUIRED, so no mouse axis or wheel ever
 * reached the game. A system device needs no polling once acquired. */
COM_METHOD(dev, Poll, 1)
{
    device_t *d = (device_t *)void_com_host(THIS_);
    return d->acquired ? DI_NOEFFECT : DIERR_NOTACQUIRED;
}
COM_METHOD(dev, SendDeviceData, 5) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, EnumEffectsInFile, 5) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, WriteEffectToFile, 5) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, BuildActionMap, 4) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, SetActionMap, 4) { return DIERR_UNSUPPORTED; }
COM_METHOD(dev, GetImageInfo, 2) { return DIERR_UNSUPPORTED; }

static const void_fn device_methods[] = {
    dev_QueryInterface, dev_AddRef, dev_Release, dev_GetCapabilities, dev_EnumObjects, dev_GetProperty,
    dev_SetProperty, dev_Acquire, dev_Unacquire, dev_GetDeviceState, dev_GetDeviceData, dev_SetDataFormat,
    dev_SetEventNotification, dev_SetCooperativeLevel, dev_GetObjectInfo, dev_GetDeviceInfo, dev_RunControlPanel,
    dev_Initialize, dev_CreateEffect, dev_EnumEffects, dev_GetEffectInfo, dev_GetForceFeedbackState,
    dev_SendForceFeedbackCommand, dev_EnumCreatedEffectObjects, dev_Escape, dev_Poll, dev_SendDeviceData,
    dev_EnumEffectsInFile, dev_WriteEffectToFile, dev_BuildActionMap, dev_SetActionMap, dev_GetImageInfo,
};
static void_com_class device_class = { "IDirectInputDevice8", 32, device_methods, 0 };

/* ------------------------------------------------------------ IDirectInput8 */
COM_METHOD(di, QueryInterface, 3)
{
    dinput_t *d = (dinput_t *)void_com_host(THIS_);
    if (void_guid_equal(ARG(1), IID_IDirectInput8A) || void_guid_equal(ARG(1), IID_IDirectInput8W) ||
        void_guid_equal(ARG(1), IID_IUnknown)) {
        void_com_addref(&d->com);
        MEM32(ARG(2)) = THIS_;
        return 0;
    }
    MEM32(ARG(2)) = 0;
    return E_NOINTERFACE_;
}
COM_METHOD(di, AddRef, 1) { return void_com_addref(&((dinput_t *)void_com_host(THIS_))->com); }
COM_METHOD(di, Release, 1) { return void_com_release(&((dinput_t *)void_com_host(THIS_))->com); }

extern int void_android_touch_only(void) __attribute__((weak));
static int dinput_mouse_present(void)
{
    return 1;
}

COM_METHOD(di, CreateDevice, 4)
{
    dinput_t *di = (dinput_t *)void_com_host(THIS_);
    int kind;
    if (void_guid_equal(ARG(1), GUID_SysKeyboard)) kind = DEV_KEYBOARD;
    else if (void_guid_equal(ARG(1), GUID_SysMouse)) kind = DEV_MOUSE;
    else if (void_guid_equal(ARG(1), GUID_Pad) || void_guid_equal(ARG(1), GUID_Pad2)) kind = DEV_PAD;
    else {
        char g[40];
        void_guid_format(ARG(1), g);
        void_log("[dinput] CreateDevice(%s): no such device", g);
        MEM32(ARG(2)) = 0;
        return DIERR_DEVICENOTREG;
    }
    if (kind == DEV_MOUSE && !dinput_mouse_present()) {
        MEM32(ARG(2)) = 0;
        return DIERR_DEVICENOTREG;
    }
    device_t *d = (device_t *)calloc(1, sizeof *d);
    for(unsigned i=0;i<8;++i) { d->axis_min[i]=-32767; d->axis_max[i]=32767; }
    d->kind = kind;
    d->player = void_guid_equal(ARG(1), GUID_Pad2);
    d->wide = di->wide;
    MEM32(ARG(2)) = void_com_wrap(&d->com, &device_class, 0);
    void_log("[dinput] created %s device %08X", kind == DEV_KEYBOARD ? "keyboard" : kind == DEV_PAD ? "pad" : "mouse", MEM32(ARG(2)));
    return DI_OK;
}

/* A second pad for the split screen (ss_ui_touch.c), handed to the game's own enumeration callback. */
void void_dinput_second_pad(uint32_t callback, uint32_t ref)
{
    uint32_t inst = void_galloc(580), args[2] = { inst, ref };
    MEM32(inst) = 580;
    fill_instance(inst, DEV_PAD, 0);
    memcpy(GPTR(inst + 4), GUID_Pad2, 16);
    void_call_guest(callback, 2, args, 1);
    void_gfree(inst);
}

COM_METHOD(di, EnumDevices, 5)
{
    dinput_t *di = (dinput_t *)void_com_host(THIS_);
    uint32_t type = ARG(1), callback = ARG(2), ref = ARG(3);
    uint32_t inst = void_galloc(1100);
    int kinds[3] = { DEV_KEYBOARD, DEV_MOUSE, DEV_PAD };
    for (int i = 0; i < 3; ++i) {
        int k = kinds[i];
        int match = type == 0 || type == 1 || (type == 2 && k == DEV_MOUSE) || (type == 3 && k == DEV_KEYBOARD) ||
            (type == 4 && k == DEV_PAD) || (type == 0x15 && k == DEV_PAD) || (type == 0x13 && k == DEV_KEYBOARD) || (type == 0x12 && k == DEV_MOUSE);
        if (!match || (k == DEV_MOUSE && !dinput_mouse_present())) continue;
        MEM32(inst) = di->wide ? 1100u : 580u;
        fill_instance(inst, k, di->wide);
        uint32_t args[2] = { inst, ref };
        if (!void_call_guest(callback, 2, args, 1)) break;
    }
    void_gfree(inst);
    return DI_OK;
}

COM_METHOD(di, GetDeviceStatus, 2)
{
    if (void_guid_equal(ARG(1), GUID_SysMouse) && !dinput_mouse_present()) return DIERR_DEVICENOTREG;
    return (void_guid_equal(ARG(1), GUID_Pad) || void_guid_equal(ARG(1), GUID_SysKeyboard) || void_guid_equal(ARG(1), GUID_SysMouse)) ? DI_OK : DIERR_DEVICENOTREG;
}
COM_METHOD(di, RunControlPanel, 3) { return DI_OK; }
COM_METHOD(di, Initialize, 3) { return DI_OK; }
COM_METHOD(di, FindDevice, 4) { return DIERR_DEVICENOTREG; }
COM_METHOD(di, EnumDevicesBySemantics, 6) { return DI_OK; }
COM_METHOD(di, ConfigureDevices, 5) { return DIERR_UNSUPPORTED; }

static const void_fn dinput_methods[] = {
    di_QueryInterface, di_AddRef, di_Release, di_CreateDevice, di_EnumDevices, di_GetDeviceStatus,
    di_RunControlPanel, di_Initialize, di_FindDevice, di_EnumDevicesBySemantics, di_ConfigureDevices,
};
static void_com_class dinput_class = { "IDirectInput8", 11, dinput_methods, 0 };

static uint32_t dinput_create(uint32_t riid, uint32_t out)
{
    int wide = void_guid_equal(riid, IID_IDirectInput8W);
    if (!wide && !void_guid_equal(riid, IID_IDirectInput8A)) {
        char g[40];
        void_guid_format(riid, g);
        void_log("[dinput] DirectInput8Create(%s): unsupported interface", g);
        return E_NOINTERFACE_;
    }
    dinput_t *d = (dinput_t *)calloc(1, sizeof *d);
    d->wide = wide;
    MEM32(out) = void_com_wrap(&d->com, &dinput_class, 0);
    void_log("[dinput] DirectInput8Create(%s) = %08X", wide ? "W" : "A", MEM32(out));
    return DI_OK;
}

uint32_t crashday_dinput_create(uint32_t riid, uint32_t out)
{
    return dinput_create(riid, out);
}

WINAPI_EXPORT("dinput8.dll", DirectInput8Create, 5)
{
    return dinput_create(ARG(2), ARG(3));
}
