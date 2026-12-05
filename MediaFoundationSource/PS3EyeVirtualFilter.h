// PS3EyeVirtualFilter.h
// DirectShow Virtual Camera Filter for PS3 Eye
// Reads from shared memory - works on Windows 10+

#pragma once

// Use the baseclasses from the DirectShowFilter folder
#include "..\DirectShowFilter\baseclasses\streams.h"
#include "PS3EyeSharedMemory.h"
#include <dshow.h>
#include <initguid.h>
#include <ks.h>
#include <ksmedia.h>

// Filter CLSID
// {A1B2C3D4-1234-5678-9ABC-DEF012345678}
DEFINE_GUID(CLSID_PS3EyeVirtualCam, 0xa1b2c3d4, 0x1234, 0x5678, 0x9a, 0xbc,
            0xde, 0xf0, 0x12, 0x34, 0x56, 0x78);

// Filter Name
#define FILTER_NAME L"PS3 Eye Virtual Camera"

//------------------------------------------------------------------------------
// PS3EyeVirtualPin - Output pin that delivers frames
//------------------------------------------------------------------------------
class PS3EyeVirtualCam;

class PS3EyeVirtualPin : public CSourceStream, public IKsPropertySet,
                        public IAMStreamConfig {
public:
  PS3EyeVirtualPin(HRESULT *phr, PS3EyeVirtualCam *pParent, LPCWSTR pPinName);
  virtual ~PS3EyeVirtualPin();

  // IUnknown: answer on the pin itself so IKsPropertySet - and not only the
  // filter's own interfaces - is reachable through QueryInterface
  STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;
  STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void **ppv) override;

  // IKsPropertySet - capture applications (ffmpeg, browsers via the Media
  // Foundation bridge, OBS) only accept a pin that reports PIN_CATEGORY_CAPTURE
  STDMETHODIMP Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                   DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                   DWORD *pcbReturned) override;
  STDMETHODIMP Set(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                   DWORD cbInstanceData, LPVOID pPropData,
                   DWORD cbPropData) override;
    STDMETHODIMP QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                              DWORD *pTypeSupport) override;

  // IAMStreamConfig - applications (and the Media Foundation bridge used by
  // browsers) need this to enumerate and set the frame format
  STDMETHODIMP SetFormat(AM_MEDIA_TYPE *pmt) override;
  STDMETHODIMP GetFormat(AM_MEDIA_TYPE **ppmt) override;
  STDMETHODIMP GetNumberOfCapabilities(int *piCount, int *piSize) override;
  STDMETHODIMP GetStreamCaps(int iIndex, AM_MEDIA_TYPE **pmt,
                             BYTE *pSCC) override;

  // CSourceStream overrides
  HRESULT GetMediaType(int iPosition, CMediaType *pmt) override;
  HRESULT CheckMediaType(const CMediaType *pMediaType) override;
  HRESULT DecideBufferSize(IMemAllocator *pIMemAlloc,
                           ALLOCATOR_PROPERTIES *pProperties) override;
  HRESULT FillBuffer(IMediaSample *pSample) override;

  // Quality control
  STDMETHODIMP Notify(IBaseFilter *pSender, Quality q) override;

protected:
  PS3EyeSharedMemoryClient m_client;
  REFERENCE_TIME m_rtLastTime;
  UINT64 m_lastFrameNumber;
  CCritSec m_cSharedState;
};

//------------------------------------------------------------------------------
// PS3EyeVirtualCam - The filter itself
//------------------------------------------------------------------------------
class PS3EyeVirtualCam : public CSource {
public:
  PS3EyeVirtualCam(LPUNKNOWN lpunk, HRESULT *phr);
  virtual ~PS3EyeVirtualCam();

  static CUnknown *WINAPI CreateInstance(LPUNKNOWN lpunk, HRESULT *phr);

  // Optional interfaces
  DECLARE_IUNKNOWN;
};
