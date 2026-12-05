// PS3EyeVirtualFilter.cpp
// DirectShow Virtual Camera Filter Implementation
// Reads frames from shared memory and provides them as a video source

#include "PS3EyeVirtualFilter.h"
#include <dvdmedia.h>
#include <wmcodecdsp.h>

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "winmm.lib")

// Filter registration
const AMOVIESETUP_MEDIATYPE sudOpPinTypes = {&MEDIATYPE_Video,
                                             &MEDIASUBTYPE_RGB24};

const AMOVIESETUP_PIN sudOpPin = {L"Output",
                                  FALSE, // Not rendered
                                  TRUE,  // Output
                                  FALSE, // Can't have zero
                                  FALSE, // Can't have multiple
                                  &CLSID_NULL, nullptr, 1, &sudOpPinTypes};

const AMOVIESETUP_FILTER sudFilter = {&CLSID_PS3EyeVirtualCam, FILTER_NAME,
                                      MERIT_DO_NOT_USE, // Don't auto-insert
                                      1, &sudOpPin};

// Factory template
CFactoryTemplate g_Templates[] = {{FILTER_NAME, &CLSID_PS3EyeVirtualCam,
                                   PS3EyeVirtualCam::CreateInstance, nullptr,
                                   &sudFilter}};
int g_cTemplates = sizeof(g_Templates) / sizeof(g_Templates[0]);

// DLL exports
STDAPI DllRegisterServer() {
  HRESULT hr = AMovieDllRegisterServer2(TRUE);
  if (FAILED(hr))
    return hr;

  // Register in Video Input Device Category so apps can find us
  IFilterMapper2 *pFM2 = nullptr;
  hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                        IID_IFilterMapper2, (void **)&pFM2);
  if (SUCCEEDED(hr)) {
    REGFILTER2 rf2;
    rf2.dwVersion = 1;
    rf2.dwMerit = MERIT_DO_NOT_USE;
    rf2.cPins = 1;
    rf2.rgPins = &sudOpPin;

    hr = pFM2->RegisterFilter(
        CLSID_PS3EyeVirtualCam, FILTER_NAME, nullptr,
        &CLSID_VideoInputDeviceCategory, // Video capture source category!
        FILTER_NAME, &rf2);

    pFM2->Release();
  }
  return hr;
}

STDAPI DllUnregisterServer() {
  // Unregister from category first
  IFilterMapper2 *pFM2 = nullptr;
  HRESULT hr =
      CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                       IID_IFilterMapper2, (void **)&pFM2);
  if (SUCCEEDED(hr)) {
    pFM2->UnregisterFilter(&CLSID_VideoInputDeviceCategory, FILTER_NAME,
                           CLSID_PS3EyeVirtualCam);
    pFM2->Release();
  }

  return AMovieDllRegisterServer2(FALSE);
}

extern "C" BOOL WINAPI DllEntryPoint(HINSTANCE, ULONG, LPVOID);

BOOL APIENTRY DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID lpReserved) {
  return DllEntryPoint(hModule, dwReason, lpReserved);
}

//------------------------------------------------------------------------------
// PS3EyeVirtualCam Implementation
//------------------------------------------------------------------------------

PS3EyeVirtualCam::PS3EyeVirtualCam(LPUNKNOWN lpunk, HRESULT *phr)
    : CSource(NAME("PS3 Eye Virtual Camera"), lpunk, CLSID_PS3EyeVirtualCam) {
  ASSERT(phr);
  CAutoLock cAutoLock(&m_cStateLock);

  // Create output pin. CSourceStream's constructor registers the pin with
  // CSource itself (AddPin), and its destructor removes it again, so the pin
  // must not be pushed into m_paStreams here.
  HRESULT hrPin = S_OK;
  PS3EyeVirtualPin *pPin = new PS3EyeVirtualPin(&hrPin, this, L"Video");
  if (pPin == nullptr) {
    if (phr)
      *phr = E_OUTOFMEMORY;
  } else if (FAILED(hrPin)) {
    if (phr)
      *phr = hrPin;
  }
}

PS3EyeVirtualCam::~PS3EyeVirtualCam() {
  // Pin is deleted by base class
}

CUnknown *WINAPI PS3EyeVirtualCam::CreateInstance(LPUNKNOWN lpunk,
                                                  HRESULT *phr) {
  ASSERT(phr);
  PS3EyeVirtualCam *pNewFilter = new PS3EyeVirtualCam(lpunk, phr);

  if (pNewFilter == nullptr) {
    if (phr)
      *phr = E_OUTOFMEMORY;
  }

  return pNewFilter;
}

//------------------------------------------------------------------------------
// PS3EyeVirtualPin Implementation
//------------------------------------------------------------------------------

PS3EyeVirtualPin::PS3EyeVirtualPin(HRESULT *phr, PS3EyeVirtualCam *pParent,
                                   LPCWSTR pPinName)
    : CSourceStream(NAME("PS3 Eye Virtual Pin"), phr, pParent, pPinName),
      m_rtLastTime(0), m_lastFrameNumber(0) {}

PS3EyeVirtualPin::~PS3EyeVirtualPin() { m_client.Disconnect(); }

STDMETHODIMP PS3EyeVirtualPin::QueryInterface(REFIID riid, void **ppv) {
  return NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP_(ULONG) PS3EyeVirtualPin::AddRef() {
  return NonDelegatingAddRef();
}

STDMETHODIMP_(ULONG) PS3EyeVirtualPin::Release() {
  return NonDelegatingRelease();
}

STDMETHODIMP PS3EyeVirtualPin::NonDelegatingQueryInterface(REFIID riid,
                                                          void **ppv) {
  CheckPointer(ppv, E_POINTER);

  if (riid == IID_IKsPropertySet) {
    return GetInterface((IKsPropertySet *)this, ppv);
  }
  if (riid == IID_IAMStreamConfig) {
    return GetInterface((IAMStreamConfig *)this, ppv);
  }

  return CSourceStream::NonDelegatingQueryInterface(riid, ppv);
}

STDMETHODIMP PS3EyeVirtualPin::Get(REFGUID guidPropSet, DWORD dwPropID,
                                   LPVOID pInstanceData, DWORD cbInstanceData,
                                   LPVOID pPropData, DWORD cbPropData,
                                   DWORD *pcbReturned) {
  UNREFERENCED_PARAMETER(pInstanceData);
  UNREFERENCED_PARAMETER(cbInstanceData);

  if (guidPropSet != AMPROPSETID_Pin) {
    return E_PROP_SET_UNSUPPORTED;
  }
  if (dwPropID != AMPROPERTY_PIN_CATEGORY) {
    return E_PROP_ID_UNSUPPORTED;
  }
  if (pPropData == nullptr && pcbReturned == nullptr) {
    return E_POINTER;
  }

  if (pcbReturned != nullptr) {
    *pcbReturned = sizeof(GUID);
  }
  if (pPropData == nullptr) {
    return S_OK;
  }
  if (cbPropData < sizeof(GUID)) {
    return E_UNEXPECTED;
  }

  *(GUID *)pPropData = PIN_CATEGORY_CAPTURE;
  return S_OK;
}

STDMETHODIMP PS3EyeVirtualPin::Set(REFGUID guidPropSet, DWORD dwPropID,
                                   LPVOID pInstanceData, DWORD cbInstanceData,
                                   LPVOID pPropData, DWORD cbPropData) {
  UNREFERENCED_PARAMETER(guidPropSet);
  UNREFERENCED_PARAMETER(dwPropID);
  UNREFERENCED_PARAMETER(pInstanceData);
  UNREFERENCED_PARAMETER(cbInstanceData);
  UNREFERENCED_PARAMETER(pPropData);
  UNREFERENCED_PARAMETER(cbPropData);
  return E_NOTIMPL;
}

STDMETHODIMP PS3EyeVirtualPin::QuerySupported(REFGUID guidPropSet,
                                              DWORD dwPropID,
                                              DWORD *pTypeSupport) {
  CheckPointer(pTypeSupport, E_POINTER);

  if (guidPropSet != AMPROPSETID_Pin) {
    return E_PROP_SET_UNSUPPORTED;
  }
  if (dwPropID != AMPROPERTY_PIN_CATEGORY) {
    return E_PROP_ID_UNSUPPORTED;
  }

  *pTypeSupport = KSPROPERTY_SUPPORT_GET;
  return S_OK;
}

//------------------------------------------------------------------------------
// IAMStreamConfig
//------------------------------------------------------------------------------

STDMETHODIMP PS3EyeVirtualPin::SetFormat(AM_MEDIA_TYPE *pmt) {
  CheckPointer(pmt, E_POINTER);

  CAutoLock cAutoLock(m_pFilter->pStateLock());

  if (IsConnected()) {
    return VFW_E_ALREADY_CONNECTED;
  }

  CMediaType cmt(*pmt);
  HRESULT hr = CheckMediaType(&cmt);
  if (FAILED(hr)) {
    return hr;
  }

  m_mt = cmt;
  return S_OK;
}

STDMETHODIMP PS3EyeVirtualPin::GetFormat(AM_MEDIA_TYPE **ppmt) {
  CheckPointer(ppmt, E_POINTER);

  CAutoLock cAutoLock(m_pFilter->pStateLock());

  if (m_mt.formattype == GUID_NULL) {
    HRESULT hr = GetMediaType(0, &m_mt);
    if (FAILED(hr)) {
      return hr;
    }
  }

  *ppmt = CreateMediaType(&m_mt);
  return *ppmt ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP PS3EyeVirtualPin::GetNumberOfCapabilities(int *piCount,
                                                       int *piSize) {
  CheckPointer(piCount, E_POINTER);
  CheckPointer(piSize, E_POINTER);

  *piCount = 1;
  *piSize = sizeof(VIDEO_STREAM_CONFIG_CAPS);
  return S_OK;
}

STDMETHODIMP PS3EyeVirtualPin::GetStreamCaps(int iIndex, AM_MEDIA_TYPE **ppmt,
                                             BYTE *pSCC) {
  CheckPointer(ppmt, E_POINTER);

  if (iIndex != 0) {
    return S_FALSE;
  }

  CMediaType cmt;
  HRESULT hr = GetMediaType(0, &cmt);
  if (FAILED(hr)) {
    return hr;
  }

  *ppmt = CreateMediaType(&cmt);
  if (*ppmt == nullptr) {
    return E_OUTOFMEMORY;
  }

  if (pSCC != nullptr) {
    VIDEO_STREAM_CONFIG_CAPS *pCaps = (VIDEO_STREAM_CONFIG_CAPS *)pSCC;
    ZeroMemory(pCaps, sizeof(*pCaps));

    pCaps->guid = MEDIATYPE_Video;
    pCaps->VideoStandard = AnalogVideo_None;
    pCaps->InputSize.cx = PS3EYE_WIDTH;
    pCaps->InputSize.cy = PS3EYE_HEIGHT;
    pCaps->MinCroppingSize.cx = PS3EYE_WIDTH;
    pCaps->MinCroppingSize.cy = PS3EYE_HEIGHT;
    pCaps->MaxCroppingSize.cx = PS3EYE_WIDTH;
    pCaps->MaxCroppingSize.cy = PS3EYE_HEIGHT;
    pCaps->CropGranularityX = 1;
    pCaps->CropGranularityY = 1;
    pCaps->CropAlignX = 1;
    pCaps->CropAlignY = 1;
    pCaps->MinOutputSize.cx = PS3EYE_WIDTH;
    pCaps->MinOutputSize.cy = PS3EYE_HEIGHT;
    pCaps->MaxOutputSize.cx = PS3EYE_WIDTH;
    pCaps->MaxOutputSize.cy = PS3EYE_HEIGHT;
    pCaps->OutputGranularityX = 1;
    pCaps->OutputGranularityY = 1;
    pCaps->StretchTapsX = 0;
    pCaps->StretchTapsY = 0;
    pCaps->ShrinkTapsX = 0;
    pCaps->ShrinkTapsY = 0;
    pCaps->MinFrameInterval = 10000000 / PS3EYE_FPS;
    pCaps->MaxFrameInterval = 10000000 / PS3EYE_FPS;
    pCaps->MinBitsPerSecond =
        PS3EYE_WIDTH * PS3EYE_HEIGHT * 24 * PS3EYE_FPS;
    pCaps->MaxBitsPerSecond =
        PS3EYE_WIDTH * PS3EYE_HEIGHT * 24 * PS3EYE_FPS;
  }

  return S_OK;
}

HRESULT PS3EyeVirtualPin::GetMediaType(int iPosition, CMediaType *pmt) {
  CheckPointer(pmt, E_POINTER);
  CAutoLock cAutoLock(m_pFilter->pStateLock());

  if (iPosition < 0)
    return E_INVALIDARG;
  if (iPosition > 0)
    return VFW_S_NO_MORE_ITEMS;

  // Set up RGB24 video format
  VIDEOINFO *pvi = (VIDEOINFO *)pmt->AllocFormatBuffer(sizeof(VIDEOINFO));
  if (pvi == nullptr)
    return E_OUTOFMEMORY;

  ZeroMemory(pvi, sizeof(VIDEOINFO));

  pvi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  pvi->bmiHeader.biWidth = PS3EYE_WIDTH;
  pvi->bmiHeader.biHeight = PS3EYE_HEIGHT; // Positive = bottom-up
  pvi->bmiHeader.biPlanes = 1;
  pvi->bmiHeader.biBitCount = 24;
  pvi->bmiHeader.biCompression = BI_RGB;
  pvi->bmiHeader.biSizeImage = PS3EYE_FRAME_SIZE;

  // Frame timing
  pvi->AvgTimePerFrame = 10000000 / PS3EYE_FPS; // 100ns units

  pmt->SetType(&MEDIATYPE_Video);
  pmt->SetFormatType(&FORMAT_VideoInfo);
  pmt->SetTemporalCompression(FALSE);
  pmt->SetSubtype(&MEDIASUBTYPE_RGB24);
  pmt->SetSampleSize(PS3EYE_FRAME_SIZE);

  return S_OK;
}

HRESULT PS3EyeVirtualPin::CheckMediaType(const CMediaType *pMediaType) {
  CheckPointer(pMediaType, E_POINTER);

  if (*pMediaType->Type() != MEDIATYPE_Video) {
    return E_INVALIDARG;
  }

  if (*pMediaType->Subtype() != MEDIASUBTYPE_RGB24) {
    return E_INVALIDARG;
  }

  if (*pMediaType->FormatType() != FORMAT_VideoInfo) {
    return E_INVALIDARG;
  }

  VIDEOINFO *pvi = (VIDEOINFO *)pMediaType->Format();
  if (pvi == nullptr) {
    return E_INVALIDARG;
  }

  if (pvi->bmiHeader.biWidth != PS3EYE_WIDTH ||
      abs(pvi->bmiHeader.biHeight) != PS3EYE_HEIGHT) {
    return E_INVALIDARG;
  }

  return S_OK;
}

HRESULT PS3EyeVirtualPin::DecideBufferSize(IMemAllocator *pIMemAlloc,
                                           ALLOCATOR_PROPERTIES *pProperties) {
  CheckPointer(pIMemAlloc, E_POINTER);
  CheckPointer(pProperties, E_POINTER);
  CAutoLock cAutoLock(m_pFilter->pStateLock());

  pProperties->cBuffers = 1;
  pProperties->cbBuffer = PS3EYE_FRAME_SIZE;

  ALLOCATOR_PROPERTIES actual;
  HRESULT hr = pIMemAlloc->SetProperties(pProperties, &actual);
  if (FAILED(hr))
    return hr;

  if (actual.cbBuffer < pProperties->cbBuffer) {
    return E_FAIL;
  }

  return S_OK;
}

HRESULT PS3EyeVirtualPin::FillBuffer(IMediaSample *pSample) {
  CheckPointer(pSample, E_POINTER);
  CAutoLock cAutoLock(&m_cSharedState);

  // Get buffer pointer
  BYTE *pData;
  HRESULT hr = pSample->GetPointer(&pData);
  if (FAILED(hr))
    return hr;

  bool gotFrame = false;
  UINT64 frameNumber = 0, timestamp = 0;

  // Connect to shared memory if not connected
  if (!m_client.IsConnected()) {
    m_client.Connect();
  }

  // Wait for the next new frame (this client's own marker decides), then copy
  if (m_client.IsConnected()) {
    if (m_client.WaitForFrame(100)) {
      gotFrame = m_client.ReadFrame(pData, PS3EYE_FRAME_SIZE, &frameNumber,
                                    &timestamp);
    }
  }

  if (!gotFrame) {
    // No capture service or no frame yet: deliver a black frame so the graph
    // keeps running and every sample carries a valid timestamp.
    ZeroMemory(pData, PS3EYE_FRAME_SIZE);
    Sleep(33); // One frame period
  }

  pSample->SetActualDataLength(PS3EYE_FRAME_SIZE);

  // Set timestamps - a source pin must always stamp its samples
  REFERENCE_TIME rtStart = m_rtLastTime;
  REFERENCE_TIME rtStop = rtStart + (10000000 / PS3EYE_FPS);
  pSample->SetTime(&rtStart, &rtStop);
  m_rtLastTime = rtStop;

  pSample->SetSyncPoint(TRUE);

  return S_OK;
}

STDMETHODIMP PS3EyeVirtualPin::Notify(IBaseFilter *pSender, Quality q) {
  // Quality control - we ignore it for now
  return E_NOTIMPL;
}
