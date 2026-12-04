// SPDX-License-Identifier: GPL-2.0-or-later
// Media Foundation virtual camera source for the Labtec Webcam Notebook.
// Loaded by the Windows Camera Frame Server after MFCreateVirtualCamera (Windows 11).
// Structure follows VCamSample by Simon Mourier (MIT): Activator -> MediaSource -> MediaStream.
// Order matters: Media Foundation headers before ks.h (which redefines GUID_NULL), ksproxy.h after ks.h.
#include <windows.h>
#include <initguid.h>
#include <propvarutil.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include <wrl/implements.h>
#pragma warning(push)
#pragma warning(disable : 4324)  // padding inside WRL headers
#include <wrl/module.h>
#pragma warning(pop)

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>

#include "attributes.h"
#include "frames.h"

#include <ks.h>
#include <ksproxy.h>
#include <ksmedia.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mfsensorgroup.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "runtimeobject.lib")  // WRL error origination

using Microsoft::WRL::ChainInterfaces;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

// Two virtual cameras share the physical webcam, each with its own fixed exposure preset.
struct CameraClass {
    GUID clsid;
    const wchar_t* key;  // HKLM\Software\Classes\CLSID\...
    int preset;          // ZcSettings::preset
};
static const CameraClass kCameras[] = {
    // "Labtec Webcam - Sombre" (same class id as version 1.0.0)
    {{0xdb6a484c, 0x8d6f, 0x46c5, {0xb1, 0x83, 0xe7, 0xdc, 0x3d, 0x07, 0xee, 0x62}},
     L"Software\\Classes\\CLSID\\{DB6A484C-8D6F-46C5-B183-E7DC3D07EE62}", 0},
    // "Labtec Webcam - Claire"
    {{0xdb713261, 0x0b71, 0x4bd3, {0x80, 0xe8, 0x15, 0x5d, 0xb4, 0x35, 0xab, 0x90}},
     L"Software\\Classes\\CLSID\\{DB713261-0B71-4BD3-80E8-155DB435AB90}", 1},
};
static HMODULE g_module;

#define RETURN_IF_FAILED(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) return hr_; } while (0)

// ---------------------------------------------------------------- settings over IKsControl (VideoProcAmp)

namespace {

struct ProcAmp {
    ULONG id;
    LONG min, max, def;
};
const ProcAmp kProcAmps[] = {
    {KSPROPERTY_VIDEOPROCAMP_BRIGHTNESS, 0, 255, 128},
    {KSPROPERTY_VIDEOPROCAMP_CONTRAST, 0, 255, 128},
    {KSPROPERTY_VIDEOPROCAMP_GAMMA, 1, 6, 4},
    {KSPROPERTY_VIDEOPROCAMP_SHARPNESS, 0, 3, 2},
    {KSPROPERTY_VIDEOPROCAMP_POWERLINE_FREQUENCY, 0, 2, 1},
};

int* Field(ZcSettings& s, ULONG id) {
    switch (id) {
        case KSPROPERTY_VIDEOPROCAMP_BRIGHTNESS: return &s.brightness;
        case KSPROPERTY_VIDEOPROCAMP_CONTRAST: return &s.contrast;
        case KSPROPERTY_VIDEOPROCAMP_GAMMA: return &s.gamma;
        case KSPROPERTY_VIDEOPROCAMP_SHARPNESS: return &s.sharpness;
        default: return &s.lightFreq;
    }
}

HRESULT ProcAmpProperty(FrameProvider& fp, PKSPROPERTY p, LPVOID data, ULONG len, ULONG* ret) {
    *ret = 0;
    if (!IsEqualGUID(p->Set, PROPSETID_VIDCAP_VIDEOPROCAMP)) return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    const ProcAmp* pa = nullptr;
    for (const auto& a : kProcAmps)
        if (a.id == p->Id) pa = &a;
    if (!pa) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    if (p->Flags & (KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_DEFAULTVALUES)) {
        if ((p->Flags & KSPROPERTY_TYPE_BASICSUPPORT) && len == sizeof(ULONG)) {
            *static_cast<ULONG*>(data) = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
            *ret = sizeof(ULONG);
            return S_OK;
        }
        struct Desc {
            KSPROPERTY_DESCRIPTION d;
            KSPROPERTY_MEMBERSHEADER h;
            union { KSPROPERTY_STEPPING_LONG step; LONG def; } v;
        } r{};
        const bool basic = (p->Flags & KSPROPERTY_TYPE_BASICSUPPORT) != 0;
        const ULONG need = sizeof(KSPROPERTY_DESCRIPTION) + sizeof(KSPROPERTY_MEMBERSHEADER) +
                           (basic ? sizeof(KSPROPERTY_STEPPING_LONG) : sizeof(LONG));
        r.d.AccessFlags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
        r.d.DescriptionSize = need;
        r.d.PropTypeSet.Set = KSPROPTYPESETID_General;
        r.d.PropTypeSet.Id = VT_I4;
        r.d.MembersListCount = 1;
        r.h.MembersCount = 1;
        if (basic) {
            r.h.MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
            r.h.MembersSize = sizeof(KSPROPERTY_STEPPING_LONG);
            r.v.step.SteppingDelta = 1;
            r.v.step.Bounds.SignedMinimum = pa->min;
            r.v.step.Bounds.SignedMaximum = pa->max;
        } else {
            r.h.MembersFlags = KSPROPERTY_MEMBER_VALUES;
            r.h.MembersSize = sizeof(LONG);
            r.h.Flags = KSPROPERTY_MEMBER_FLAG_DEFAULT;
            r.v.def = pa->def;
        }
        if (len == 0) {
            *ret = need;
            return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        }
        if (len < sizeof(KSPROPERTY_DESCRIPTION)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        *ret = std::min(len, need);
        memcpy(data, &r, *ret);
        return S_OK;
    }

    if (len < sizeof(KSPROPERTY_VIDEOPROCAMP_S)) {
        *ret = sizeof(KSPROPERTY_VIDEOPROCAMP_S);
        return len == 0 ? HRESULT_FROM_WIN32(ERROR_MORE_DATA) : HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    auto* v = static_cast<KSPROPERTY_VIDEOPROCAMP_S*>(data);
    ZcSettings s = fp.Settings();
    if (p->Flags & KSPROPERTY_TYPE_GET) {
        v->Value = *Field(s, pa->id);
        v->Flags = KSPROPERTY_VIDEOPROCAMP_FLAGS_MANUAL;
        v->Capabilities = KSPROPERTY_VIDEOPROCAMP_FLAGS_MANUAL;
        *ret = sizeof(KSPROPERTY_VIDEOPROCAMP_S);
        return S_OK;
    }
    if (p->Flags & KSPROPERTY_TYPE_SET) {
        if (v->Value < pa->min || v->Value > pa->max) return E_INVALIDARG;
        *Field(s, pa->id) = v->Value;
        fp.SetSettings(s);
        return S_OK;
    }
    return E_INVALIDARG;
}

}  // namespace

// ---------------------------------------------------------------- stream

class MediaStream : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>,
                                        IMFAttributes, IKsControl> {
public:
    HRESULT RuntimeClassInitialize(IMFMediaSource* source, std::shared_ptr<FrameProvider> frames) {
        source_ = source;
        frames_ = std::move(frames);
        RETURN_IF_FAILED(MFCreateAttributes(&attrs_, 4));
        attrs_->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE);
        attrs_->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
        attrs_->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
        attrs_->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
        RETURN_IF_FAILED(MFCreateEventQueue(&queue_));

        ComPtr<IMFMediaType> type;
        RETURN_IF_FAILED(MFCreateMediaType(&type));
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, kVcamWidth, kVcamHeight);
        type->SetUINT32(MF_MT_DEFAULT_STRIDE, kVcamWidth);
        MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, 30, 1);
        MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        type->SetUINT32(MF_MT_AVG_BITRATE, kVcamWidth * kVcamHeight * 12 * 30);
        IMFMediaType* types[] = {type.Get()};
        RETURN_IF_FAILED(MFCreateStreamDescriptor(0, 1, types, &descriptor_));
        ComPtr<IMFMediaTypeHandler> handler;
        RETURN_IF_FAILED(descriptor_->GetMediaTypeHandler(&handler));
        return handler->SetCurrentMediaType(type.Get());
    }

    HRESULT SetAllocator(IUnknown* a) {
        std::lock_guard<std::mutex> lk(m_);
        allocator_.Reset();
        return a->QueryInterface(IID_PPV_ARGS(&allocator_));
    }

    HRESULT Start(IMFMediaType* type) {
        std::lock_guard<std::mutex> lk(m_);
        if (!queue_) return MF_E_SHUTDOWN;
        if (!allocator_) RETURN_IF_FAILED(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&allocator_)));
        if (type) RETURN_IF_FAILED(allocator_->InitializeSampleAllocator(10, type));
        frames_->Start();
        state_ = MF_STREAM_STATE_RUNNING;
        return queue_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
    }

    HRESULT Stop() {
        std::lock_guard<std::mutex> lk(m_);
        if (!queue_) return MF_E_SHUTDOWN;
        if (state_ != MF_STREAM_STATE_STOPPED && allocator_) allocator_->UninitializeSampleAllocator();
        frames_->Stop();
        state_ = MF_STREAM_STATE_STOPPED;
        return queue_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
    }

    void Shutdown() {
        std::lock_guard<std::mutex> lk(m_);
        if (queue_) queue_->Shutdown();
        queue_.Reset();
        frames_->Stop();
        descriptor_.Reset();
        source_.Reset();
        allocator_.Reset();
    }

    MF_STREAM_STATE State() {
        std::lock_guard<std::mutex> lk(m_);
        return state_;
    }

    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* st) override { auto q = Queue(); return q ? q->BeginGetEvent(cb, st) : MF_E_SHUTDOWN; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) override { auto q = Queue(); return q ? q->EndGetEvent(r, e) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent** e) override { auto q = Queue(); return q ? q->GetEvent(f, e) : MF_E_SHUTDOWN; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT s, const PROPVARIANT* v) override {
        auto q = Queue();
        return q ? q->QueueEventParamVar(t, g, s, v) : MF_E_SHUTDOWN;
    }

    // IMFMediaStream
    STDMETHODIMP GetMediaSource(IMFMediaSource** s) override {
        std::lock_guard<std::mutex> lk(m_);
        if (!source_) return MF_E_SHUTDOWN;
        return source_.CopyTo(s);
    }
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** d) override {
        std::lock_guard<std::mutex> lk(m_);
        if (!descriptor_) return MF_E_SHUTDOWN;
        return descriptor_.CopyTo(d);
    }
    STDMETHODIMP RequestSample(IUnknown* token) override {
        std::lock_guard<std::mutex> lk(m_);
        if (!queue_ || !allocator_) return MF_E_SHUTDOWN;
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buf;
        RETURN_IF_FAILED(allocator_->AllocateSample(&sample));
        RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buf));
        ComPtr<IMF2DBuffer2> buf2d;
        if (SUCCEEDED(buf.As(&buf2d))) {
            BYTE *scan0 = nullptr, *start = nullptr;
            LONG pitch = 0;
            DWORD len = 0;
            RETURN_IF_FAILED(buf2d->Lock2DSize(MF2DBuffer_LockFlags_Write, &scan0, &pitch, &start, &len));
            frames_->FillNv12(scan0, pitch);
            buf2d->Unlock2D();
        } else {
            BYTE* p = nullptr;
            DWORD max = 0;
            RETURN_IF_FAILED(buf->Lock(&p, &max, nullptr));
            if (max >= kVcamWidth * kVcamHeight * 3 / 2) frames_->FillNv12(p, kVcamWidth);
            buf->Unlock();
            buf->SetCurrentLength(kVcamWidth * kVcamHeight * 3 / 2);
        }
        sample->SetSampleTime(MFGetSystemTime());
        sample->SetSampleDuration(333333);
        if (token) sample->SetUnknown(MFSampleExtension_Token, token);
        return queue_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
    }

    // IMFMediaStream2
    STDMETHODIMP SetStreamState(MF_STREAM_STATE v) override {
        if (v == State()) return S_OK;
        if (v == MF_STREAM_STATE_RUNNING) return Start(nullptr);
        if (v == MF_STREAM_STATE_STOPPED) return Stop();
        std::lock_guard<std::mutex> lk(m_);
        state_ = v;
        return S_OK;
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* v) override {
        *v = State();
        return S_OK;
    }

    // IKsControl
    STDMETHODIMP KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

    ZC_FORWARD_ATTRIBUTES(attrs_)

private:
    ComPtr<IMFMediaEventQueue> Queue() {
        std::lock_guard<std::mutex> lk(m_);
        return queue_;
    }

    std::mutex m_;
    MF_STREAM_STATE state_ = MF_STREAM_STATE_STOPPED;
    ComPtr<IMFAttributes> attrs_;
    ComPtr<IMFMediaEventQueue> queue_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<IMFMediaSource> source_;
    ComPtr<IMFVideoSampleAllocatorEx> allocator_;
    std::shared_ptr<FrameProvider> frames_;
};

// ---------------------------------------------------------------- source

class MediaSource : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFMediaSourceEx, IMFMediaSource, IMFMediaEventGenerator>,
                                        IMFAttributes, IMFGetService, IKsControl, IMFSampleAllocatorControl> {
public:
    HRESULT RuntimeClassInitialize(IMFAttributes* from, int preset) {
        RETURN_IF_FAILED(MFCreateAttributes(&attrs_, 4));
        if (from) RETURN_IF_FAILED(from->CopyAllItems(attrs_.Get()));
        ComPtr<IMFSensorProfileCollection> profiles;
        ComPtr<IMFSensorProfile> legacy;
        if (SUCCEEDED(MFCreateSensorProfileCollection(&profiles)) &&
            SUCCEEDED(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &legacy)) &&
            SUCCEEDED(legacy->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))")) && SUCCEEDED(profiles->AddProfile(legacy.Get())))
            attrs_->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, profiles.Get());

        frames_ = std::make_shared<FrameProvider>(preset);
        RETURN_IF_FAILED(Microsoft::WRL::MakeAndInitialize<MediaStream>(&stream_, this, frames_));
        ComPtr<IMFStreamDescriptor> sd;
        RETURN_IF_FAILED(stream_->GetStreamDescriptor(&sd));
        IMFStreamDescriptor* sds[] = {sd.Get()};
        RETURN_IF_FAILED(MFCreatePresentationDescriptor(1, sds, &descriptor_));
        return MFCreateEventQueue(&queue_);
    }

    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* st) override { auto q = Queue(); return q ? q->BeginGetEvent(cb, st) : MF_E_SHUTDOWN; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) override { auto q = Queue(); return q ? q->EndGetEvent(r, e) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent** e) override { auto q = Queue(); return q ? q->GetEvent(f, e) : MF_E_SHUTDOWN; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT s, const PROPVARIANT* v) override {
        auto q = Queue();
        return q ? q->QueueEventParamVar(t, g, s, v) : MF_E_SHUTDOWN;
    }

    // IMFMediaSource
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** pd) override {
        std::lock_guard<std::mutex> lk(m_);
        if (!descriptor_) return MF_E_SHUTDOWN;
        return descriptor_->Clone(pd);
    }
    STDMETHODIMP GetCharacteristics(DWORD* c) override {
        *c = MFMEDIASOURCE_IS_LIVE;
        return S_OK;
    }
    STDMETHODIMP Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
    STDMETHODIMP Start(IMFPresentationDescriptor* pd, const GUID* fmt, const PROPVARIANT*) override {
        if (!pd) return E_POINTER;
        if (fmt && *fmt != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        std::lock_guard<std::mutex> lk(m_);
        if (!queue_) return MF_E_SHUTDOWN;
        DWORD n = 0;
        RETURN_IF_FAILED(pd->GetStreamDescriptorCount(&n));
        if (n != 1) return E_INVALIDARG;
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        RETURN_IF_FAILED(pd->GetStreamDescriptorByIndex(0, &selected, &sd));
        const bool running = stream_->State() != MF_STREAM_STATE_STOPPED;
        if (selected && !running) {
            RETURN_IF_FAILED(descriptor_->SelectStream(0));
            ComPtr<IUnknown> unk;
            stream_.As(&unk);
            RETURN_IF_FAILED(queue_->QueueEventParamUnk(MENewStream, GUID_NULL, S_OK, unk.Get()));
            ComPtr<IMFMediaTypeHandler> h;
            ComPtr<IMFMediaType> type;
            RETURN_IF_FAILED(sd->GetMediaTypeHandler(&h));
            RETURN_IF_FAILED(h->GetCurrentMediaType(&type));
            RETURN_IF_FAILED(stream_->Start(type.Get()));
        } else if (!selected && running) {
            descriptor_->DeselectStream(0);
            RETURN_IF_FAILED(stream_->Stop());
        }
        PROPVARIANT t;
        InitPropVariantFromInt64(MFGetSystemTime(), &t);
        return queue_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &t);
    }
    STDMETHODIMP Stop() override {
        std::lock_guard<std::mutex> lk(m_);
        if (!queue_) return MF_E_SHUTDOWN;
        RETURN_IF_FAILED(stream_->Stop());
        descriptor_->DeselectStream(0);
        PROPVARIANT t;
        InitPropVariantFromInt64(MFGetSystemTime(), &t);
        return queue_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &t);
    }
    STDMETHODIMP Shutdown() override {
        std::lock_guard<std::mutex> lk(m_);
        if (!queue_) return MF_E_SHUTDOWN;
        queue_->Shutdown();
        queue_.Reset();
        stream_->Shutdown();
        descriptor_.Reset();
        return S_OK;
    }

    // IMFMediaSourceEx
    STDMETHODIMP GetSourceAttributes(IMFAttributes** a) override { return attrs_.CopyTo(a); }
    STDMETHODIMP GetStreamAttributes(DWORD id, IMFAttributes** a) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        return stream_.CopyTo(a);
    }
    STDMETHODIMP SetD3DManager(IUnknown*) override { return S_OK; }  // CPU frames only

    // IMFGetService
    STDMETHODIMP GetService(REFGUID, REFIID, LPVOID*) override { return MF_E_UNSUPPORTED_SERVICE; }

    // IMFSampleAllocatorControl
    STDMETHODIMP SetDefaultAllocator(DWORD id, IUnknown* a) override {
        if (id != 0 || !a) return E_INVALIDARG;
        return stream_->SetAllocator(a);
    }
    STDMETHODIMP GetAllocatorUsage(DWORD id, DWORD* in, MFSampleAllocatorUsage* usage) override {
        if (id != 0 || !in || !usage) return E_INVALIDARG;
        *in = id;
        *usage = MFSampleAllocatorUsage_UsesProvidedAllocator;
        return S_OK;
    }

    // IKsControl
    STDMETHODIMP KsProperty(PKSPROPERTY p, ULONG plen, LPVOID data, ULONG len, ULONG* ret) override {
        if (!p || !ret || plen < sizeof(KSPROPERTY)) return E_POINTER;
        return ProcAmpProperty(*frames_, p, data, len, ret);
    }
    STDMETHODIMP KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

    ZC_FORWARD_ATTRIBUTES(attrs_)

private:
    ComPtr<IMFMediaEventQueue> Queue() {
        std::lock_guard<std::mutex> lk(m_);
        return queue_;
    }

    std::mutex m_;
    ComPtr<IMFAttributes> attrs_;
    ComPtr<IMFMediaEventQueue> queue_;
    ComPtr<IMFPresentationDescriptor> descriptor_;
    ComPtr<MediaStream> stream_;
    std::shared_ptr<FrameProvider> frames_;
};

// ---------------------------------------------------------------- activator

class Activator : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFActivate, IMFAttributes>> {
public:
    HRESULT RuntimeClassInitialize(const CameraClass* cam) {
        cam_ = cam;
        RETURN_IF_FAILED(MFCreateAttributes(&attrs_, 4));
        attrs_->SetUINT32(MF_VIRTUALCAMERA_PROVIDE_ASSOCIATED_CAMERA_SOURCES, 1);
        return attrs_->SetGUID(MFT_TRANSFORM_CLSID_Attribute, cam->clsid);
    }
    STDMETHODIMP ActivateObject(REFIID riid, void** ppv) override {
        std::lock_guard<std::mutex> lk(m_);
        if (!source_) RETURN_IF_FAILED(Microsoft::WRL::MakeAndInitialize<MediaSource>(&source_, attrs_.Get(), cam_->preset));
        return source_.CopyTo(riid, ppv);
    }
    STDMETHODIMP ShutdownObject() override { return S_OK; }
    STDMETHODIMP DetachObject() override {
        std::lock_guard<std::mutex> lk(m_);
        source_.Reset();
        return S_OK;
    }
    ZC_FORWARD_ATTRIBUTES(attrs_)

private:
    std::mutex m_;
    const CameraClass* cam_ = nullptr;
    ComPtr<IMFAttributes> attrs_;
    ComPtr<MediaSource> source_;
};

// ---------------------------------------------------------------- COM plumbing

class Factory : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IClassFactory> {
public:
    explicit Factory(const CameraClass* cam) : cam_(cam) {}
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (outer) return CLASS_E_NOAGGREGATION;
        ComPtr<Activator> a;
        RETURN_IF_FAILED(Microsoft::WRL::MakeAndInitialize<Activator>(&a, cam_));
        return a.CopyTo(riid, ppv);
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        auto& mod = Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule();
        lock ? mod.IncrementObjectCount() : mod.DecrementObjectCount();
        return S_OK;
    }

private:
    const CameraClass* cam_;
};

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

STDAPI DllCanUnloadNow() {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().GetObjectCount() == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    for (const auto& cam : kCameras) {
        if (clsid != cam.clsid) continue;
        auto f = Make<Factory>(&cam);
        return f ? f.CopyTo(riid, ppv) : E_OUTOFMEMORY;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

// The Frame Server is a service: the classes must be registered machine-wide (HKLM).
STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(g_module, path, MAX_PATH)) return HRESULT_FROM_WIN32(GetLastError());
    static const wchar_t both[] = L"Both";
    for (const auto& cam : kCameras) {
        HKEY k;
        const std::wstring key = std::wstring(cam.key) + L"\\InprocServer32";
        LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr);
        if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
        st = RegSetValueExW(k, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(path), static_cast<DWORD>((wcslen(path) + 1) * 2));
        if (st == ERROR_SUCCESS) st = RegSetValueExW(k, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(both), sizeof(both));
        RegCloseKey(k);
        if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
    }
    return S_OK;
}

STDAPI DllUnregisterServer() {
    HRESULT hr = S_OK;
    for (const auto& cam : kCameras) {
        const LSTATUS st = RegDeleteTreeW(HKEY_LOCAL_MACHINE, cam.key);
        if (st != ERROR_SUCCESS && st != ERROR_FILE_NOT_FOUND) hr = HRESULT_FROM_WIN32(st);
    }
    return hr;
}
