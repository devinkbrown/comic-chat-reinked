// onyxcall.cpp: the Onyx room call window (see onyxcall.h).
//
// The signalling follows the portable client's call dialog: a PING barrier so
// earlier replies are out of the way, MEDIA JOIN for voice (and video), an
// ANSWER (or an OFFER when the room has none yet), then the server's NATIVE
// endpoint and NATIVE-MACKEY frame key. Frames are authenticated with
// HMAC-SHA256 truncated to 16 bytes, keyed per direction from that key.
// Audio is 20-ms blocks of 48 kHz mono through the Windows wave devices; video
// is the camera through Media Foundation, a picture every 125 ms. Media
// Foundation is loaded only when a camera is wanted, so the client still runs
// on editions of Windows without it.
#include "stdafx.h"
#include "resource.h"
#include "onyxcall.h"
#include "uitheme.h"
#include "../portable/ircv3.h"

#include <ws2tcpip.h>
#include <mstcpip.h>
#include <mmsystem.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <atlbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ws2_32.lib")

// Calls need the x64 build: Onyx is reached only over its verified TLS, and
// the Cadence codecs come with it.
#ifdef COMIC_CHAT_HAS_ARMORTLS

// The Cadence codecs, from the ArmorTLS library (armortls/cadence.zig).
extern "C" {
void cc_vox_encode(const int16_t* pcm, uint8_t* out);
void cc_vox_decode(const uint8_t* coded, int16_t* out);
size_t cc_vis_encode(const uint8_t* pixels, uint8_t* out);
bool cc_vis_decode(const uint8_t* coded, size_t length, uint8_t* out);
}

namespace {

constexpr size_t kHeader = 23, kTag = 16, kMaxVideo = 14400;
constexpr size_t kSamples = 960, kVoiceBytes = 480;     // 20 ms at 48 kHz
constexpr int kVideoWidth = 80, kVideoHeight = 60;
constexpr size_t kPlane = kVideoWidth * kVideoHeight;
constexpr uint8_t kVoice = 1, kVideo = 2;
constexpr int kPlayoutBuffers = 3, kCaptureBuffers = 4;
constexpr UINT WM_CALL_UDP = WM_APP + 0x341;
constexpr UINT WM_CALL_FRAME = WM_APP + 0x342;
constexpr UINT WM_CALL_CAMERA_FAILED = WM_APP + 0x343;
constexpr UINT WM_CALL_RESOLVED = WM_APP + 0x344;
constexpr UINT_PTR kDeadlineTimer = 1, kWatchTimer = 2;

using Bytes = std::vector<uint8_t>;
using Block = std::array<int16_t, kSamples>;
using Plane = std::array<uint8_t, kPlane>;

void Wipe(Bytes& bytes)
{
    if (!bytes.empty()) SecureZeroMemory(bytes.data(), bytes.size());
    bytes.clear();
}

// --- Frames ------------------------------------------------------------------

BCRYPT_ALG_HANDLE HmacAlgorithm()
{
    static BCRYPT_ALG_HANDLE algorithm = [] {
        BCRYPT_ALG_HANDLE handle = nullptr;
        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr,
                                                        BCRYPT_ALG_HANDLE_HMAC_FLAG)))
            handle = nullptr;
        return handle;
    }();
    return algorithm;
}

bool Hmac(const Bytes& key, const uint8_t* data, size_t size, uint8_t (&out)[32])
{
    BCRYPT_ALG_HANDLE algorithm = HmacAlgorithm();
    if (!algorithm || key.empty()) return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(algorithm, &hash, nullptr, 0, const_cast<PUCHAR>(key.data()),
                                         static_cast<ULONG>(key.size()), 0)))
        return false;
    const bool ok = BCRYPT_SUCCESS(BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0)) &&
                    BCRYPT_SUCCESS(BCryptFinishHash(hash, out, sizeof(out), 0));
    BCryptDestroyHash(hash);
    return ok;
}

Bytes FrameKey(const Bytes& master, uint32_t stream, bool outbound)
{
    if (master.size() != 32 || !stream) return {};
    std::string label = outbound ? "onyx native endpoint capability v1 c2s frame"
                                 : "onyx native endpoint capability v1 s2c frame";
    label.push_back('\0');
    for (int shift = 24; shift >= 0; shift -= 8) label.push_back(static_cast<char>((stream >> shift) & 0xFF));
    uint8_t key[32];
    if (!Hmac(master, reinterpret_cast<const uint8_t*>(label.data()), label.size(), key)) return {};
    Bytes result(key, key + 32);
    SecureZeroMemory(key, sizeof(key));
    return result;
}

void Put32(uint8_t* at, uint32_t value)
{
    for (int i = 0; i < 4; ++i) at[i] = static_cast<uint8_t>(value >> (8 * i));
}
void Put64(uint8_t* at, uint64_t value)
{
    for (int i = 0; i < 8; ++i) at[i] = static_cast<uint8_t>(value >> (8 * i));
}
uint32_t Get32(const uint8_t* at)
{
    return at[0] | (at[1] << 8) | (at[2] << 16) | (static_cast<uint32_t>(at[3]) << 24);
}

bool ValidSize(uint8_t kind, size_t size)
{
    return (kind == kVoice && size == kVoiceBytes) ||
           (kind == kVideo && size > 0 && size <= kMaxVideo && size % 3 == 0);
}

Bytes Pack(uint32_t stream, uint32_t sequence, uint64_t timestamp, uint8_t kind, const uint8_t* payload,
           size_t size, const Bytes& key)
{
    if (!stream || key.size() != 32 || !ValidSize(kind, size)) return {};
    Bytes frame(kHeader + size + kTag);
    Put32(&frame[0], static_cast<uint32_t>(size));
    frame[4] = 64;
    Put32(&frame[5], stream);
    Put32(&frame[9], sequence);
    Put64(&frame[13], timestamp);
    frame[21] = 1;
    frame[22] = kind;
    memcpy(&frame[kHeader], payload, size);
    uint8_t tag[32];
    if (!Hmac(key, frame.data(), kHeader + size, tag)) return {};
    memcpy(&frame[kHeader + size], tag, kTag);
    return frame;
}

struct Frame {
    uint32_t stream = 0, sequence = 0;
    uint8_t kind = 0;
    const uint8_t* payload = nullptr;
    size_t size = 0;
};

bool Unpack(const uint8_t* packet, size_t length, const Bytes& key, Frame& frame)
{
    if (length <= kHeader + kTag || key.size() != 32) return false;
    const size_t size = length - kHeader - kTag;
    if (size > kMaxVideo || packet[4] != 64 || packet[21] != 1 || Get32(packet) != size) return false;
    const uint8_t kind = packet[22];
    const uint32_t stream = Get32(packet + 5);
    if (!stream || !ValidSize(kind, size)) return false;
    uint8_t expected[32];
    if (!Hmac(key, packet, kHeader + size, expected)) return false;
    unsigned difference = 0;
    for (size_t i = 0; i < kTag; ++i) difference |= expected[i] ^ packet[kHeader + size + i];
    if (difference) return false;
    frame.stream = stream;
    frame.sequence = Get32(packet + 9);
    frame.kind = kind;
    frame.payload = packet + kHeader;
    frame.size = size;
    return true;
}

// Playout is immediate: old, repeated and excess streams are dropped.
class PlayoutOrder {
    std::map<uint32_t, uint32_t> last_;
public:
    bool Accept(uint32_t stream, uint32_t sequence)
    {
        auto it = last_.find(stream);
        if (it == last_.end()) {
            if (last_.size() >= 128) return false;
            last_.emplace(stream, sequence);
            return true;
        }
        const uint32_t distance = sequence - it->second;
        if (!distance || distance >= 0x80000000u) return false;
        it->second = sequence;
        return true;
    }
    void Clear() { last_.clear(); }
};

// The video profile's 80x60 pixels are RGB332.
uint8_t To332(int r, int g, int b)
{
    return static_cast<uint8_t>((r & 224) | ((g & 224) >> 3) | (b >> 6));
}
uint32_t FromRgb332(uint8_t p)
{
    const uint32_t r = (p >> 5) * 255 / 7, g = ((p >> 2) & 7) * 255 / 7, b = (p & 3) * 85;
    return (r << 16) | (g << 8) | b;
}

// --- Cameras -----------------------------------------------------------------

// Media Foundation, loaded when first wanted. Windows N editions lack it
// unless the Media Feature Pack is installed.
struct MediaFoundation {
    HRESULT (WINAPI* CreateAttributes)(IMFAttributes**, UINT32) = nullptr;
    HRESULT (WINAPI* EnumDeviceSources)(IMFAttributes*, IMFActivate***, UINT32*) = nullptr;
    HRESULT (WINAPI* CreateSourceReaderFromMediaSource)(IMFMediaSource*, IMFAttributes*, IMFSourceReader**) = nullptr;
    HRESULT (WINAPI* CreateMediaType)(IMFMediaType**) = nullptr;
    bool ready = false;
};

template <class F>
bool Bind(HMODULE module, const char* name, F& function)
{
    function = module ? reinterpret_cast<F>(GetProcAddress(module, name)) : nullptr;
    return function != nullptr;
}

const MediaFoundation& Mf()
{
    static const MediaFoundation api = [] {
        MediaFoundation mf;
        HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE core = LoadLibraryExW(L"mf.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE reader = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HRESULT (WINAPI* startup)(ULONG, DWORD) = nullptr;
        if (Bind(plat, "MFStartup", startup) && Bind(plat, "MFCreateAttributes", mf.CreateAttributes) &&
            Bind(plat, "MFCreateMediaType", mf.CreateMediaType) &&
            Bind(core, "MFEnumDeviceSources", mf.EnumDeviceSources) &&
            Bind(reader, "MFCreateSourceReaderFromMediaSource", mf.CreateSourceReaderFromMediaSource))
            mf.ready = SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));
        return mf;
    }();
    return api;
}

struct Camera {
    CString name;
    std::wstring link;      // the device's symbolic link
};

// Every video capture device, or none.
template <class Visit>
bool EachCamera(Visit visit)
{
    const MediaFoundation& mf = Mf();
    if (!mf.ready) return false;
    CComPtr<IMFAttributes> query;
    if (FAILED(mf.CreateAttributes(&query, 1)) ||
        FAILED(query->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)))
        return false;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(mf.EnumDeviceSources(query, &devices, &count))) return false;
    bool stopped = false;
    for (UINT32 i = 0; i < count; ++i) {
        if (!stopped) stopped = !visit(devices[i]);
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    return true;
}

std::wstring StringOf(IMFActivate* device, const GUID& key)
{
    WCHAR* text = nullptr;
    UINT32 length = 0;
    std::wstring result;
    if (SUCCEEDED(device->GetAllocatedString(key, &text, &length)) && text) {
        result.assign(text, length);
        CoTaskMemFree(text);
    }
    return result;
}

std::vector<Camera> Cameras()
{
    std::vector<Camera> cameras;
    EachCamera([&](IMFActivate* device) {
        Camera camera;
        camera.name = CString(StringOf(device, MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME).c_str());
        camera.link = StringOf(device, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK);
        if (camera.name.IsEmpty()) camera.name = "Camera";
        cameras.push_back(camera);
        return true;
    });
    return cameras;
}

// What the window and its camera thread share. The thread keeps its own
// reference, so the window may close while a frame is being read.
struct CameraFeed {
    std::atomic<bool> running{ true };
    std::mutex lock;
    Plane plane{};
    HWND window = nullptr;
    std::wstring link;      // empty: the first camera
};

// Reads the camera, shrinks a picture to 80x60 every 125 ms and posts it.
bool RunCamera(CameraFeed& feed)
{
    const MediaFoundation& mf = Mf();
    if (!mf.ready) return false;
    CComPtr<IMFMediaSource> source;
    EachCamera([&](IMFActivate* device) {
        if (!feed.link.empty() && StringOf(device, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK) != feed.link)
            return true;
        device->ActivateObject(IID_PPV_ARGS(&source));
        return false;
    });
    if (!source) return false;
    CComPtr<IMFAttributes> options;
    CComPtr<IMFSourceReader> reader;
    CComPtr<IMFMediaType> wanted, chosen;
    UINT32 width = 0, height = 0;
    const DWORD video = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    const bool opened =
        SUCCEEDED(mf.CreateAttributes(&options, 1)) &&
        SUCCEEDED(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) &&
        SUCCEEDED(mf.CreateSourceReaderFromMediaSource(source, options, &reader)) &&
        SUCCEEDED(mf.CreateMediaType(&wanted)) && SUCCEEDED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
        SUCCEEDED(wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) &&
        SUCCEEDED(reader->SetCurrentMediaType(video, nullptr, wanted)) &&
        SUCCEEDED(reader->GetCurrentMediaType(video, &chosen)) &&
        SUCCEEDED(MFGetAttributeSize(chosen, MF_MT_FRAME_SIZE, &width, &height)) && width >= kVideoWidth &&
        height >= kVideoHeight;
    if (!opened) {
        source->Shutdown();
        return false;
    }
    // A negative stride is a picture stored bottom row first.
    LONG stride = static_cast<LONG>(width * 4);
    UINT32 defaultStride = 0;
    if (SUCCEEDED(chosen->GetUINT32(MF_MT_DEFAULT_STRIDE, &defaultStride))) stride = static_cast<LONG>(defaultStride);
    const size_t pitch = static_cast<size_t>(stride < 0 ? -stride : stride);

    ULONGLONG last = 0;
    bool ok = true;
    while (feed.running) {
        DWORD stream = 0, flags = 0;
        LONGLONG time = 0;
        CComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(video, 0, &stream, &flags, &time, &sample)) ||
            (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            ok = !feed.running;
            break;
        }
        const ULONGLONG now = GetTickCount64();
        if (!sample || now - last < 125) continue;
        last = now;
        CComPtr<IMFMediaBuffer> buffer;
        BYTE* data = nullptr;
        DWORD length = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length)))
            continue;
        if (length >= pitch * height) {
            Plane plane;
            for (int y = 0; y < kVideoHeight; ++y) {
                const UINT32 top = y * height / kVideoHeight, bottom = (std::max)(top + 1, (y + 1) * height / kVideoHeight);
                for (int x = 0; x < kVideoWidth; ++x) {
                    const UINT32 left = x * width / kVideoWidth, right = (std::max)(left + 1, (x + 1) * width / kVideoWidth);
                    // Average a few points of the area this pixel covers.
                    unsigned r = 0, g = 0, b = 0, n = 0;
                    const UINT32 stepY = (std::max)(1u, (bottom - top) / 3), stepX = (std::max)(1u, (right - left) / 3);
                    for (UINT32 sy = top; sy < bottom; sy += stepY) {
                        const UINT32 row = stride < 0 ? height - 1 - sy : sy;
                        const BYTE* line = data + row * pitch;
                        for (UINT32 sx = left; sx < right; sx += stepX) {
                            b += line[sx * 4];
                            g += line[sx * 4 + 1];
                            r += line[sx * 4 + 2];
                            ++n;
                        }
                    }
                    plane[y * kVideoWidth + x] = To332(r / n, g / n, b / n);
                }
            }
            {
                std::lock_guard<std::mutex> hold(feed.lock);
                feed.plane = plane;
            }
            PostMessage(feed.window, WM_CALL_FRAME, 0, 0);
        }
        buffer->Unlock();
    }
    source->Shutdown();
    return ok;
}

DWORD WINAPI CameraThread(LPVOID parameter)
{
    std::unique_ptr<std::shared_ptr<CameraFeed>> handed(static_cast<std::shared_ptr<CameraFeed>*>(parameter));
    std::shared_ptr<CameraFeed> feed = *handed;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (!RunCamera(*feed) && feed->running) PostMessage(feed->window, WM_CALL_CAMERA_FAILED, 0, 0);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

// --- Endpoints ---------------------------------------------------------------

bool Numeric(const std::string& host, uint16_t port, sockaddr_storage& out, int& length)
{
    addrinfo hints = {}, * found = nullptr;
    hints.ai_flags = AI_NUMERICHOST;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found) return false;
    length = static_cast<int>(found->ai_addrlen);
    memcpy(&out, found->ai_addr, found->ai_addrlen);
    freeaddrinfo(found);
    if (out.ss_family == AF_INET) reinterpret_cast<sockaddr_in&>(out).sin_port = htons(port);
    else if (out.ss_family == AF_INET6) reinterpret_cast<sockaddr_in6&>(out).sin6_port = htons(port);
    else return false;
    return true;
}

bool Loopback(const sockaddr_storage& a)
{
    if (a.ss_family == AF_INET) return (ntohl(reinterpret_cast<const sockaddr_in&>(a).sin_addr.s_addr) >> 24) == 127;
    if (a.ss_family == AF_INET6) return IN6_IS_ADDR_LOOPBACK(&reinterpret_cast<const sockaddr_in6&>(a).sin6_addr) != 0;
    return false;
}

// Not a broadcast, multicast or unspecified address, nor loopback unless the
// IRC server itself is on this computer.
bool Usable(const sockaddr_storage& a, bool peerIsLoopback)
{
    if (a.ss_family == AF_INET) {
        const uint32_t ip = ntohl(reinterpret_cast<const sockaddr_in&>(a).sin_addr.s_addr);
        if (!ip || ip == 0xFFFFFFFFu || (ip >> 28) == 0xE) return false;
    } else if (a.ss_family == AF_INET6) {
        const in6_addr& ip = reinterpret_cast<const sockaddr_in6&>(a).sin6_addr;
        if (IN6_IS_ADDR_UNSPECIFIED(&ip) || IN6_IS_ADDR_MULTICAST(&ip)) return false;
    } else {
        return false;
    }
    return !Loopback(a) || peerIsLoopback;
}

bool SameEndpoint(const sockaddr_storage& a, const sockaddr_storage& b)
{
    if (a.ss_family != b.ss_family) return false;
    if (a.ss_family == AF_INET) {
        const auto& x = reinterpret_cast<const sockaddr_in&>(a);
        const auto& y = reinterpret_cast<const sockaddr_in&>(b);
        return x.sin_port == y.sin_port && x.sin_addr.s_addr == y.sin_addr.s_addr;
    }
    const auto& x = reinterpret_cast<const sockaddr_in6&>(a);
    const auto& y = reinterpret_cast<const sockaddr_in6&>(b);
    return x.sin6_port == y.sin6_port && !memcmp(&x.sin6_addr, &y.sin6_addr, sizeof(x.sin6_addr));
}

bool DnsName(const std::string& name)
{
    if (name.empty() || name.size() > 254) return false;
    size_t label = 0;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '.') {
            if (!label || name[i - 1] == '-') return false;
            label = 0;
            continue;
        }
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alnum && !(c == '-' && label)) return false;
        if (++label > 63) return false;
    }
    return true;
}

// A host name looked up away from the window.
struct Lookup {
    HWND window = nullptr;
    unsigned token = 0;
    std::string host;
    uint16_t port = 0;
    int family = AF_UNSPEC;     // the IRC connection's, preferred
    bool peerIsLoopback = false;
    sockaddr_storage address = {};
    int length = 0;
};

DWORD WINAPI LookupThread(LPVOID parameter)
{
    std::unique_ptr<Lookup> lookup(static_cast<Lookup*>(parameter));
    addrinfo hints = {}, * found = nullptr;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(lookup->host.c_str(), nullptr, &hints, &found) == 0) {
        for (const addrinfo* at = found; at; at = at->ai_next) {
            if (at->ai_addrlen > sizeof(sockaddr_storage)) continue;
            sockaddr_storage address = {};
            memcpy(&address, at->ai_addr, at->ai_addrlen);
            if (!Usable(address, lookup->peerIsLoopback)) continue;
            if (!lookup->length || address.ss_family == lookup->family) {
                lookup->address = address;
                lookup->length = static_cast<int>(at->ai_addrlen);
            }
            if (address.ss_family == lookup->family) break;
        }
        freeaddrinfo(found);
    }
    if (lookup->address.ss_family == AF_INET)
        reinterpret_cast<sockaddr_in&>(lookup->address).sin_port = htons(lookup->port);
    else if (lookup->address.ss_family == AF_INET6)
        reinterpret_cast<sockaddr_in6&>(lookup->address).sin6_port = htons(lookup->port);
    const HWND window = lookup->window;
    if (PostMessage(window, WM_CALL_RESOLVED, 0, reinterpret_cast<LPARAM>(lookup.get()))) lookup.release();
    return 0;
}

// --- Devices -----------------------------------------------------------------

void FillWaveDevices(CComboBox& box, bool input)
{
    CString keep;
    if (box.GetCurSel() > 0) box.GetLBText(box.GetCurSel(), keep);
    box.ResetContent();
    box.SetItemData(box.AddString(input ? "System default microphone" : "System default speaker"), WAVE_MAPPER);
    const UINT count = input ? waveInGetNumDevs() : waveOutGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        CStringW name;
        if (input) {
            WAVEINCAPSW caps = {};
            if (waveInGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
            name = caps.szPname;
        } else {
            WAVEOUTCAPSW caps = {};
            if (waveOutGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
            name = caps.szPname;
        }
        box.SetItemData(box.AddString(CString(name)), i);
    }
    const int found = keep.IsEmpty() ? 0 : box.FindStringExact(-1, keep);
    box.SetCurSel(found >= 0 ? found : 0);
}

const WAVEFORMATEX kVoiceFormat = { WAVE_FORMAT_PCM, 1, 48000, 96000, 2, 16, 0 };

// --- The window --------------------------------------------------------------

class COnyxCallDlg : public CDialog {
public:
    COnyxCallDlg(std::string room, onyx_link::Session session)
        : CDialog(IDD_ONYXCALL), m_room(std::move(room)), m_session(std::move(session)) {}

    const std::string& Room() const { return m_room; }
    const void* Socket() const { return m_session.socket; }
    bool InCall() const { return m_phase != Phase::idle; }
    bool Receive(const ircv3::Message& message);

protected:
    enum class Phase { idle, draining, answering, offering, candidate, key, resolving, live };

    BOOL OnInitDialog() override;
    void OnOK() override { Start(false); }
    void OnCancel() override { DestroyWindow(); }
    void PostNcDestroy() override;
    afx_msg void OnJoinVideo() { Start(true); }
    afx_msg void OnLeave() { Stop("You left the call."); }
    afx_msg void OnTimer(UINT_PTR id);
    afx_msg void OnDestroy();
    afx_msg void OnDrawItem(int id, LPDRAWITEMSTRUCT item);
    afx_msg BOOL OnDeviceChange(UINT event, DWORD_PTR data);
    afx_msg LRESULT OnUdp(WPARAM, LPARAM);
    afx_msg LRESULT OnFrame(WPARAM, LPARAM);
    afx_msg LRESULT OnCameraFailed(WPARAM, LPARAM);
    afx_msg LRESULT OnResolved(WPARAM, LPARAM);
    afx_msg LRESULT OnCaptured(WPARAM, LPARAM);
    afx_msg LRESULT OnPlayed(WPARAM, LPARAM);
    DECLARE_MESSAGE_MAP()

private:
    bool Signal(const std::string& line) { return onyx_link::Send(m_session, m_room.c_str(), line); }
    void Start(bool video);
    void Negotiate(bool offer);
    void Stop(const std::string& reason);
    bool Candidate(const std::string& address);
    void Resolve();
    void StartMedia();
    bool OpenSpeaker();
    bool OpenMicrophone();
    void CloseAudio();
    void Publish(uint8_t kind, const uint8_t* payload, size_t size);
    void Mix(int16_t* out);
    void SetStatus(const std::string& text) { SetDlgItemText(IDC_CALL_STATUS, text.c_str()); }
    void LiveStatus();
    void UpdateControls();
    void RefreshDevices();
    void Repaint() { if (CWnd* picture = GetDlgItem(IDC_CALL_PICTURE)) picture->Invalidate(FALSE); }
    static std::string Token(const std::vector<std::string>& fields, const char* key);

    std::string m_room;
    onyx_link::Session m_session;
    Phase m_phase = Phase::idle;
    std::string m_barrier, m_candidateHost;
    bool m_withVideo = false, m_joined = false;
    uint16_t m_port = 0;
    sockaddr_storage m_endpoint = {};
    int m_endpointLength = 0;
    sockaddr_storage m_peer = {};
    bool m_peerIsLoopback = false;
    unsigned m_lookupToken = 0;
    uint32_t m_stream = 0, m_sequence = 0;
    Bytes m_outgoing, m_incoming;
    PlayoutOrder m_playout;
    ULONGLONG m_clock = 0;
    SOCKET m_udp = INVALID_SOCKET;
    std::vector<uint8_t> m_packet = std::vector<uint8_t>(kHeader + kMaxVideo + kTag + 1);

    HWAVEIN m_waveIn = nullptr;
    HWAVEOUT m_waveOut = nullptr;
    std::array<WAVEHDR, kCaptureBuffers> m_inHeaders = {};
    std::array<Block, kCaptureBuffers> m_inBlocks = {};
    std::array<WAVEHDR, kPlayoutBuffers> m_outHeaders = {};
    std::array<Block, kPlayoutBuffers> m_outBlocks = {};
    std::vector<int16_t> m_captured;
    std::map<uint32_t, std::deque<Block>> m_voices;
    std::map<uint32_t, ULONGLONG> m_heard;

    std::shared_ptr<CameraFeed> m_camera;
    std::vector<Camera> m_cameras;
    Plane m_remote = {}, m_self = {};
    bool m_haveRemote = false, m_haveSelf = false;
};

COnyxCallDlg* s_call = nullptr;

BEGIN_MESSAGE_MAP(COnyxCallDlg, CDialog)
    ON_BN_CLICKED(IDC_CALL_JOINVIDEO, OnJoinVideo)
    ON_BN_CLICKED(IDC_CALL_LEAVE, OnLeave)
    ON_WM_TIMER()
    ON_WM_DESTROY()
    ON_WM_DRAWITEM()
    ON_WM_DEVICECHANGE()
    ON_MESSAGE(WM_CALL_UDP, OnUdp)
    ON_MESSAGE(WM_CALL_FRAME, OnFrame)
    ON_MESSAGE(WM_CALL_CAMERA_FAILED, OnCameraFailed)
    ON_MESSAGE(WM_CALL_RESOLVED, OnResolved)
    ON_MESSAGE(MM_WIM_DATA, OnCaptured)
    ON_MESSAGE(MM_WOM_DONE, OnPlayed)
END_MESSAGE_MAP()

BOOL COnyxCallDlg::OnInitDialog()
{
    CDialog::OnInitDialog();
    SetWindowText(("Onyx Room Call - " + m_room).c_str());
    SetDlgItemText(IDC_HEADING, ("Call in " + m_room).c_str());
    int length = 0;
    m_peerIsLoopback = Numeric(m_session.peerAddress, 0, m_peer, length) && Loopback(m_peer);
    RefreshDevices();
    SetStatus("Join with your microphone, or with your microphone and camera.");
    UpdateControls();
    SetTimer(kWatchTimer, 1000, nullptr);
    return TRUE;
}

void COnyxCallDlg::PostNcDestroy()
{
    if (s_call == this) s_call = nullptr;
    delete this;
}

void COnyxCallDlg::OnDestroy()
{
    KillTimer(kWatchTimer);
    if (m_phase != Phase::idle) Stop({});
    CDialog::OnDestroy();
}

void COnyxCallDlg::RefreshDevices()
{
    auto* mic = static_cast<CComboBox*>(GetDlgItem(IDC_CALL_MIC));
    auto* speaker = static_cast<CComboBox*>(GetDlgItem(IDC_CALL_SPEAKER));
    auto* camera = static_cast<CComboBox*>(GetDlgItem(IDC_CALL_CAMERA));
    FillWaveDevices(*mic, true);
    FillWaveDevices(*speaker, false);
    CString keep;
    if (camera->GetCurSel() >= 0 && !m_cameras.empty()) camera->GetLBText(camera->GetCurSel(), keep);
    m_cameras = Cameras();
    camera->ResetContent();
    if (m_cameras.empty()) {
        camera->AddString("No camera available");
    } else {
        for (const Camera& each : m_cameras) camera->AddString(each.name);
    }
    const int found = keep.IsEmpty() ? 0 : camera->FindStringExact(-1, keep);
    camera->SetCurSel(found >= 0 ? found : 0);
}

BOOL COnyxCallDlg::OnDeviceChange(UINT event, DWORD_PTR data)
{
    if (m_phase == Phase::idle) {
        RefreshDevices();
        UpdateControls();
    }
    return CDialog::OnDeviceChange(event, data);
}

void COnyxCallDlg::UpdateControls()
{
    const bool allowed = onyx_link::Allowed(m_session, m_room.c_str());
    const bool idle = m_phase == Phase::idle;
    GetDlgItem(IDOK)->EnableWindow(idle && allowed);
    GetDlgItem(IDC_CALL_JOINVIDEO)->EnableWindow(idle && allowed && !m_cameras.empty());
    GetDlgItem(IDC_CALL_LEAVE)->EnableWindow(!idle);
    for (int id : { IDC_CALL_MIC, IDC_CALL_SPEAKER, IDC_CALL_CAMERA }) GetDlgItem(id)->EnableWindow(idle);
    // A disabled button can't keep the focus.
    CWnd* focus = GetFocus();
    if (focus && !focus->IsWindowEnabled()) GotoDlgCtrl(GetDlgItem(idle ? IDCANCEL : IDC_CALL_LEAVE));
}

void COnyxCallDlg::LiveStatus()
{
    const ULONGLONG now = GetTickCount64();
    int others = 0;
    for (const auto& heard : m_heard)
        if (now - heard.second < 3000) ++others;
    std::string text = m_withVideo ? "Microphone and camera on" : "Microphone on";
    if (IsDlgButtonChecked(IDC_CALL_MUTE)) text = m_withVideo ? "Muted, camera on" : "Muted";
    if (others == 0) text += " - waiting for others to join";
    else if (others == 1) text += " - 1 other person in the call";
    else text += " - " + std::to_string(others) + " others in the call";
    SetStatus(text);
}

void COnyxCallDlg::OnTimer(UINT_PTR id)
{
    if (id == kDeadlineTimer) {
        KillTimer(kDeadlineTimer);
        if (m_phase != Phase::idle && m_phase != Phase::live)
            Stop("The server did not provide a media endpoint for this call.");
        return;
    }
    if (id == kWatchTimer) {
        if (!onyx_link::Allowed(m_session, m_room.c_str())) {
            if (m_phase != Phase::idle)
                Stop("The connection or the room's call policy changed, so the call ended.");
        } else if (m_phase == Phase::live) {
            LiveStatus();
        }
        UpdateControls();
        return;
    }
    CDialog::OnTimer(id);
}

void COnyxCallDlg::Start(bool video)
{
    if (m_phase != Phase::idle || !onyx_link::Allowed(m_session, m_room.c_str())) return;
    if (video && m_cameras.empty()) {
        SetStatus("No camera is available.");
        return;
    }
    m_withVideo = video;
    m_phase = Phase::draining;
    UpdateControls();
    SetStatus("Connecting to the room call...");
    GUID guid = {};
    CoCreateGuid(&guid);
    char barrier[64];
    sprintf_s(barrier, "comic-media-%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", guid.Data1, guid.Data2,
              guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
              guid.Data4[6], guid.Data4[7]);
    m_barrier = barrier;
    SetTimer(kDeadlineTimer, 15000, nullptr);
    if (!Signal("PING :" + m_barrier)) Stop("Could not reach the server.");
}

void COnyxCallDlg::Negotiate(bool offer)
{
    m_phase = offer ? Phase::offering : Phase::answering;
    const std::string codecs = m_withVideo ? "cadencevox,cadencevis" : "cadencevox";
    if (!Signal(std::string("MEDIA ") + (offer ? "OFFER " : "ANSWER ") + m_room + " " + codecs))
        Stop("Could not negotiate this call.");
}

std::string COnyxCallDlg::Token(const std::vector<std::string>& fields, const char* key)
{
    const size_t keyLength = strlen(key);
    const std::string* value = nullptr;
    for (size_t i = 4; i < fields.size(); ++i) {
        if (fields[i].compare(0, keyLength, key) == 0) {
            if (value) return {};   // given twice
            value = &fields[i];
        }
    }
    return value ? value->substr(keyLength) : std::string();
}

bool COnyxCallDlg::Receive(const ircv3::Message& m)
{
    if (m_phase == Phase::idle || m.prefix != m_session.server) return false;
    const auto& p = m.parameters;
    if (m_phase == Phase::draining && m.command == "PONG" && !p.empty() && p.back() == m_barrier) {
        m_joined = true;
        if (!Signal("MEDIA JOIN " + m_room + " voice") || (m_withVideo && !Signal("MEDIA JOIN " + m_room + " video"))) {
            Stop("Could not join the call.");
            return true;
        }
        Negotiate(false);
        return true;
    }

    bool media = false;
    std::string failure;
    if (m.command == "FAIL" && p.size() >= 2 && p[0] == "MEDIA") {
        media = true;
        failure = p[1];
    } else if (m.command == "NOTICE" && p.size() == 2 && !_stricmp(p[0].c_str(), m_session.nick.c_str()) &&
               p[1].compare(0, 11, "FAIL MEDIA ") == 0) {
        // Onyx sends a NOTICE when standard replies were not negotiated.
        media = true;
        const std::string notice = p[1].substr(11);
        const size_t end = notice.find(": ");
        if (end != std::string::npos) failure = notice.substr(0, end);
    }
    if (media) {
        const bool code = !failure.empty() && failure.size() <= 48 &&
                          std::all_of(failure.begin(), failure.end(), [](char c) {
                              return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
                          });
        if (m_phase != Phase::draining && code) {
            if (m_phase == Phase::answering && failure == "NO_OFFER") Negotiate(true);
            else Stop("The server declined the call (" + failure + ").");
        }
        return true;
    }

    if (m.command != "EVENT" || p.size() < 4 || _stricmp(p[0].c_str(), m_session.nick.c_str()) || p[1] != "MEDIA" ||
        _stricmp(p[3].c_str(), m_room.c_str()))
        return false;
    const std::string& action = p[2];
    if ((m_phase == Phase::offering && action == "OFFER-ACK") || (m_phase == Phase::answering && action == "ANSWER-ACK")) {
        const std::string agreed = "," + Token(p, "codecs=") + ",";
        if (agreed.find(",cadencevox,") == std::string::npos ||
            (m_withVideo && agreed.find(",cadencevis,") == std::string::npos)) {
            Stop("The room does not support this kind of call.");
            return true;
        }
        m_phase = Phase::candidate;
    } else if (m_phase == Phase::candidate && action == "NATIVE") {
        const std::string stream = Token(p, "stream=");
        char* end = nullptr;
        const unsigned long id = stream.empty() ? 0 : strtoul(stream.c_str(), &end, 10);
        if (!id || id > 0xFFFFFFFFul || *end || Token(p, "mac=") != "hmac-sha256-128" || !Candidate(Token(p, "candidate="))) {
            Stop("The server supplied an invalid media endpoint.");
            return true;
        }
        m_stream = static_cast<uint32_t>(id);
        m_phase = Phase::key;
    } else if (m_phase == Phase::key && action == "NATIVE-MACKEY") {
        const std::string text = Token(p, "key=");
        Bytes master(64);
        DWORD size = static_cast<DWORD>(master.size()), skipped = 0, flags = 0;
        const bool decoded = !text.empty() &&
                             CryptStringToBinaryA(text.c_str(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64,
                                                  master.data(), &size, &skipped, &flags);
        master.resize(decoded ? size : 0);
        if (Token(p, "stream=") != std::to_string(m_stream) || master.size() != 32) {
            Wipe(master);
            Stop("The server supplied invalid stream credentials.");
            return true;
        }
        m_outgoing = FrameKey(master, m_stream, true);
        m_incoming = FrameKey(master, m_stream, false);
        Wipe(master);
        if (m_outgoing.empty() || m_incoming.empty()) {
            Stop("The call's frame keys could not be made.");
            return true;
        }
        Resolve();
    }
    return true;
}

bool COnyxCallDlg::Candidate(const std::string& address)
{
    const size_t split = address.rfind(':');
    if (split == std::string::npos || split == 0) return false;
    std::string name = address.substr(0, split);
    if (name.size() > 2 && name.front() == '[' && name.back() == ']') name = name.substr(1, name.size() - 2);
    const std::string portText = address.substr(split + 1);
    char* end = nullptr;
    const unsigned long port = portText.empty() ? 0 : strtoul(portText.c_str(), &end, 10);
    if (!port || port > 65535 || *end) return false;
    m_port = static_cast<uint16_t>(port);
    m_candidateHost.clear();
    m_endpointLength = 0;
    if (!_stricmp(name.c_str(), m_session.tlsHost.c_str()))
        return Numeric(m_session.peerAddress, m_port, m_endpoint, m_endpointLength) && Usable(m_endpoint, m_peerIsLoopback);
    if (Numeric(name, m_port, m_endpoint, m_endpointLength)) return Usable(m_endpoint, m_peerIsLoopback);
    if (!DnsName(name)) return false;
    m_candidateHost = name;
    return true;
}

void COnyxCallDlg::Resolve()
{
    m_phase = Phase::resolving;
    if (m_candidateHost.empty()) {
        StartMedia();
        return;
    }
    auto lookup = std::make_unique<Lookup>();
    lookup->window = m_hWnd;
    lookup->token = ++m_lookupToken;
    lookup->host = m_candidateHost;
    lookup->port = m_port;
    lookup->family = m_peer.ss_family;
    lookup->peerIsLoopback = m_peerIsLoopback;
    HANDLE thread = CreateThread(nullptr, 0, LookupThread, lookup.get(), 0, nullptr);
    if (!thread) {
        Stop("Could not look up the server's media address.");
        return;
    }
    lookup.release();
    CloseHandle(thread);
}

LRESULT COnyxCallDlg::OnResolved(WPARAM, LPARAM lParam)
{
    std::unique_ptr<Lookup> lookup(reinterpret_cast<Lookup*>(lParam));
    if (!lookup || lookup->token != m_lookupToken || m_phase != Phase::resolving) return 0;
    if (!lookup->length) {
        Stop("Could not resolve the server's media address.");
        return 0;
    }
    m_endpoint = lookup->address;
    m_endpointLength = lookup->length;
    StartMedia();
    return 0;
}

void COnyxCallDlg::StartMedia()
{
    if (!onyx_link::Allowed(m_session, m_room.c_str())) {
        Stop("The connection or the room's call policy changed, so the call ended.");
        return;
    }
    m_udp = socket(m_endpoint.ss_family, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_storage any = {};
    any.ss_family = m_endpoint.ss_family;
    const int anyLength = any.ss_family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in);
    if (m_udp == INVALID_SOCKET || bind(m_udp, reinterpret_cast<sockaddr*>(&any), anyLength) == SOCKET_ERROR ||
        WSAAsyncSelect(m_udp, m_hWnd, WM_CALL_UDP, FD_READ) == SOCKET_ERROR) {
        Stop("Could not open the media connection.");
        return;
    }
    // An unreachable port would otherwise end every later read.
    BOOL reset = FALSE;
    DWORD returned = 0;
    WSAIoctl(m_udp, SIO_UDP_CONNRESET, &reset, sizeof(reset), nullptr, 0, &returned, nullptr, nullptr);
    if (!OpenSpeaker()) {
        Stop("The selected speaker could not be opened.");
        return;
    }
    if (!OpenMicrophone()) {
        Stop("The selected microphone could not be opened. Check that it is connected and that "
             "Windows lets desktop apps use the microphone (Settings > Privacy & security > Microphone).");
        return;
    }
    m_phase = Phase::live;
    m_clock = GetTickCount64();
    KillTimer(kDeadlineTimer);
    UpdateControls();
    LiveStatus();
    // Silence first, so the server learns where to send the room's media.
    const uint8_t silence[kVoiceBytes] = {};
    Publish(kVoice, silence, sizeof(silence));
    if (m_phase != Phase::live || !m_withVideo) return;
    auto feed = std::make_shared<CameraFeed>();
    feed->window = m_hWnd;
    const int choice = static_cast<CComboBox*>(GetDlgItem(IDC_CALL_CAMERA))->GetCurSel();
    if (choice >= 0 && choice < static_cast<int>(m_cameras.size())) feed->link = m_cameras[choice].link;
    auto* handed = new std::shared_ptr<CameraFeed>(feed);
    HANDLE thread = CreateThread(nullptr, 0, CameraThread, handed, 0, nullptr);
    if (!thread) {
        delete handed;
        Stop("The camera could not be started.");
        return;
    }
    CloseHandle(thread);
    m_camera = feed;
}

bool COnyxCallDlg::OpenSpeaker()
{
    auto* box = static_cast<CComboBox*>(GetDlgItem(IDC_CALL_SPEAKER));
    const UINT device = static_cast<UINT>(box->GetItemData((std::max)(0, box->GetCurSel())));
    const DWORD mapped = device == WAVE_MAPPER ? 0 : WAVE_MAPPED;
    if (waveOutOpen(&m_waveOut, device, &kVoiceFormat, reinterpret_cast<DWORD_PTR>(m_hWnd), 0,
                    CALLBACK_WINDOW | mapped) != MMSYSERR_NOERROR) {
        m_waveOut = nullptr;
        return false;
    }
    for (int i = 0; i < kPlayoutBuffers; ++i) {
        WAVEHDR& header = m_outHeaders[i];
        header = {};
        m_outBlocks[i].fill(0);
        header.lpData = reinterpret_cast<LPSTR>(m_outBlocks[i].data());
        header.dwBufferLength = static_cast<DWORD>(kSamples * sizeof(int16_t));
        if (waveOutPrepareHeader(m_waveOut, &header, sizeof(header)) != MMSYSERR_NOERROR ||
            waveOutWrite(m_waveOut, &header, sizeof(header)) != MMSYSERR_NOERROR)
            return false;
    }
    return true;
}

bool COnyxCallDlg::OpenMicrophone()
{
    auto* box = static_cast<CComboBox*>(GetDlgItem(IDC_CALL_MIC));
    const UINT device = static_cast<UINT>(box->GetItemData((std::max)(0, box->GetCurSel())));
    const DWORD mapped = device == WAVE_MAPPER ? 0 : WAVE_MAPPED;
    if (waveInOpen(&m_waveIn, device, &kVoiceFormat, reinterpret_cast<DWORD_PTR>(m_hWnd), 0,
                   CALLBACK_WINDOW | mapped) != MMSYSERR_NOERROR) {
        m_waveIn = nullptr;
        return false;
    }
    for (int i = 0; i < kCaptureBuffers; ++i) {
        WAVEHDR& header = m_inHeaders[i];
        header = {};
        header.lpData = reinterpret_cast<LPSTR>(m_inBlocks[i].data());
        header.dwBufferLength = static_cast<DWORD>(kSamples * sizeof(int16_t));
        if (waveInPrepareHeader(m_waveIn, &header, sizeof(header)) != MMSYSERR_NOERROR ||
            waveInAddBuffer(m_waveIn, &header, sizeof(header)) != MMSYSERR_NOERROR)
            return false;
    }
    return waveInStart(m_waveIn) == MMSYSERR_NOERROR;
}

void COnyxCallDlg::CloseAudio()
{
    if (HWAVEIN in = std::exchange(m_waveIn, nullptr)) {
        waveInReset(in);
        for (WAVEHDR& header : m_inHeaders)
            if (header.dwFlags & WHDR_PREPARED) waveInUnprepareHeader(in, &header, sizeof(header));
        waveInClose(in);
    }
    if (HWAVEOUT out = std::exchange(m_waveOut, nullptr)) {
        waveOutReset(out);
        for (WAVEHDR& header : m_outHeaders)
            if (header.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &header, sizeof(header));
        waveOutClose(out);
    }
}

// Microphone blocks: each 20 ms becomes one voice frame.
LRESULT COnyxCallDlg::OnCaptured(WPARAM wParam, LPARAM lParam)
{
    auto* header = reinterpret_cast<WAVEHDR*>(lParam);
    if (reinterpret_cast<HWAVEIN>(wParam) != m_waveIn || !m_waveIn || m_phase != Phase::live || !header) return 0;
    const auto* samples = reinterpret_cast<const int16_t*>(header->lpData);
    m_captured.insert(m_captured.end(), samples, samples + header->dwBytesRecorded / sizeof(int16_t));
    const bool muted = IsDlgButtonChecked(IDC_CALL_MUTE) == BST_CHECKED;
    while (m_captured.size() >= kSamples && m_phase == Phase::live) {
        Block block;
        if (muted) block.fill(0);
        else std::copy_n(m_captured.begin(), kSamples, block.begin());
        m_captured.erase(m_captured.begin(), m_captured.begin() + kSamples);
        uint8_t coded[kVoiceBytes];
        cc_vox_encode(block.data(), coded);
        Publish(kVoice, coded, sizeof(coded));
    }
    if (m_waveIn && m_phase == Phase::live) waveInAddBuffer(m_waveIn, header, sizeof(WAVEHDR));
    return 0;
}

// The speaker finished a block: the next is the room's voices mixed.
LRESULT COnyxCallDlg::OnPlayed(WPARAM wParam, LPARAM lParam)
{
    auto* header = reinterpret_cast<WAVEHDR*>(lParam);
    if (reinterpret_cast<HWAVEOUT>(wParam) != m_waveOut || !m_waveOut || m_phase != Phase::live || !header) return 0;
    Mix(reinterpret_cast<int16_t*>(header->lpData));
    waveOutWrite(m_waveOut, header, sizeof(WAVEHDR));
    return 0;
}

void COnyxCallDlg::Mix(int16_t* out)
{
    std::array<int32_t, kSamples> sum = {};
    for (auto it = m_voices.begin(); it != m_voices.end();) {
        const Block& block = it->second.front();
        for (size_t i = 0; i < kSamples; ++i) sum[i] += block[i];
        it->second.pop_front();
        it = it->second.empty() ? m_voices.erase(it) : std::next(it);
    }
    for (size_t i = 0; i < kSamples; ++i) out[i] = static_cast<int16_t>((std::max)(-32768, (std::min)(32767, sum[i])));
}

void COnyxCallDlg::Publish(uint8_t kind, const uint8_t* payload, size_t size)
{
    if (m_phase != Phase::live || m_udp == INVALID_SOCKET) return;
    const Bytes packet = Pack(m_stream, ++m_sequence, GetTickCount64() - m_clock, kind, payload, size, m_outgoing);
    if (packet.empty()) return;
    if (sendto(m_udp, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0,
               reinterpret_cast<const sockaddr*>(&m_endpoint), m_endpointLength) == SOCKET_ERROR &&
        WSAGetLastError() != WSAEWOULDBLOCK)
        Stop("Could not deliver media to the server.");
}

LRESULT COnyxCallDlg::OnUdp(WPARAM wParam, LPARAM)
{
    if (static_cast<SOCKET>(wParam) != m_udp || m_udp == INVALID_SOCKET) return 0;
    bool fresh = false;
    for (int budget = 64; budget-- && m_phase == Phase::live;) {
        sockaddr_storage from = {};
        int fromLength = sizeof(from);
        const int got = recvfrom(m_udp, reinterpret_cast<char*>(m_packet.data()), static_cast<int>(m_packet.size()), 0,
                                 reinterpret_cast<sockaddr*>(&from), &fromLength);
        if (got == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if (error == WSAEMSGSIZE || error == WSAECONNRESET) continue;
            break;
        }
        Frame frame;
        if (!SameEndpoint(from, m_endpoint) || !Unpack(m_packet.data(), static_cast<size_t>(got), m_incoming, frame) ||
            !m_playout.Accept(frame.stream, frame.sequence))
            continue;
        m_heard[frame.stream] = GetTickCount64();
        if (frame.kind == kVoice) {
            auto& queue = m_voices[frame.stream];
            if (queue.size() == 3) queue.pop_front();
            Block block;
            cc_vox_decode(frame.payload, block.data());
            queue.push_back(block);
        } else if (m_withVideo && cc_vis_decode(frame.payload, frame.size, m_remote.data())) {
            m_haveRemote = fresh = true;
        }
    }
    if (fresh) Repaint();
    return 0;
}

LRESULT COnyxCallDlg::OnFrame(WPARAM, LPARAM)
{
    if (!m_camera || m_phase != Phase::live) return 0;
    {
        std::lock_guard<std::mutex> hold(m_camera->lock);
        m_self = m_camera->plane;
    }
    m_haveSelf = true;
    uint8_t coded[kMaxVideo];
    const size_t size = cc_vis_encode(m_self.data(), coded);
    if (size) Publish(kVideo, coded, size);
    Repaint();
    return 0;
}

LRESULT COnyxCallDlg::OnCameraFailed(WPARAM, LPARAM)
{
    if (m_camera && m_phase == Phase::live)
        Stop("The camera could not be started. Check that it is connected and that Windows lets desktop "
             "apps use the camera (Settings > Privacy & security > Camera).");
    return 0;
}

void COnyxCallDlg::Stop(const std::string& reason)
{
    const bool notify = std::exchange(m_joined, false);
    m_phase = Phase::idle;
    KillTimer(kDeadlineTimer);
    ++m_lookupToken;
    if (m_camera) {
        m_camera->running = false;
        m_camera.reset();
    }
    CloseAudio();
    if (m_udp != INVALID_SOCKET) {
        closesocket(m_udp);
        m_udp = INVALID_SOCKET;
    }
    Wipe(m_outgoing);
    Wipe(m_incoming);
    m_playout.Clear();
    m_voices.clear();
    m_heard.clear();
    m_captured.clear();
    m_sequence = m_stream = 0;
    m_haveRemote = m_haveSelf = false;
    if (notify) Signal("MEDIA LEAVE " + m_room);
    if (!m_hWnd || !IsWindow(m_hWnd)) return;
    if (!reason.empty()) SetStatus(reason);
    UpdateControls();
    Repaint();
}

// The room's video, or a word about the call, with your own picture in the
// corner while your camera is on.
void COnyxCallDlg::OnDrawItem(int id, LPDRAWITEMSTRUCT item)
{
    if (id != IDC_CALL_PICTURE) {
        CDialog::OnDrawItem(id, item);
        return;
    }
    const CRect area(item->rcItem);
    CDC* target = CDC::FromHandle(item->hDC);
    CDC dc;
    CBitmap bitmap;
    dc.CreateCompatibleDC(target);
    bitmap.CreateCompatibleBitmap(target, area.Width(), area.Height());
    CBitmap* oldBitmap = dc.SelectObject(&bitmap);
    const CRect rc(0, 0, area.Width(), area.Height());

    HBRUSH ground = reinterpret_cast<HBRUSH>(::SendMessage(m_hWnd, WM_CTLCOLORSTATIC,
                                                           reinterpret_cast<WPARAM>(dc.m_hDC),
                                                           reinterpret_cast<LPARAM>(item->hwndItem)));
    ::FillRect(dc.m_hDC, &rc, ground ? ground : ui::SysBrush(COLOR_BTNFACE));
    const COLORREF stage = ui::DarkMode() ? ui::Mix(ui::Window(), RGB(0, 0, 0), 30) : RGB(32, 32, 36);
    CBrush stageBrush(stage);
    CPen edge(PS_SOLID, 1, ui::Shadow());
    CBrush* oldBrush = dc.SelectObject(&stageBrush);
    CPen* oldPen = dc.SelectObject(&edge);
    const int round = MulDiv(8, GetDpiForWindow(m_hWnd), 96);
    dc.RoundRect(rc, CPoint(round, round));
    dc.SelectObject(oldPen);
    dc.SelectObject(oldBrush);

    auto paint = [&](const Plane& plane, const CRect& into) {
        std::array<uint32_t, kPlane> pixels;
        for (size_t i = 0; i < kPlane; ++i) pixels[i] = FromRgb332(plane[i]);
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = kVideoWidth;
        info.bmiHeader.biHeight = -kVideoHeight;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dc.SetStretchBltMode(HALFTONE);
        SetBrushOrgEx(dc.m_hDC, 0, 0, nullptr);
        StretchDIBits(dc.m_hDC, into.left, into.top, into.Width(), into.Height(), 0, 0, kVideoWidth, kVideoHeight,
                      pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    };
    // The largest 4:3 picture that fits, centred.
    CRect inner = rc;
    inner.DeflateRect(round / 2, round / 2);
    int width = inner.Width(), height = width * 3 / 4;
    if (height > inner.Height()) {
        height = inner.Height();
        width = height * 4 / 3;
    }
    const CRect picture(CPoint(inner.left + (inner.Width() - width) / 2, inner.top + (inner.Height() - height) / 2),
                        CSize(width, height));
    if (m_haveRemote) {
        paint(m_remote, picture);
    } else {
        const char* words = m_phase == Phase::idle  ? "Cameras in the call show here."
                            : m_phase != Phase::live ? "Joining..."
                            : m_withVideo           ? "No one else has a camera on."
                                                    : "Voice call";
        CFont* oldFont = dc.SelectObject(GetFont());
        dc.SetBkMode(TRANSPARENT);
        dc.SetTextColor(RGB(200, 200, 205));
        CRect text = rc;
        dc.DrawText(words, -1, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        dc.SelectObject(oldFont);
    }
    if (m_haveSelf && m_camera) {
        const int w = picture.Width() / 4, h = w * 3 / 4, gap = round;
        CRect self(CPoint(picture.right - w - gap, picture.bottom - h - gap), CSize(w, h));
        CRect frame = self;
        frame.InflateRect(2, 2);
        dc.FillSolidRect(frame, ui::Highlight());
        paint(m_self, self);
    }
    target->BitBlt(area.left, area.top, area.Width(), area.Height(), &dc, 0, 0, SRCCOPY);
    dc.SelectObject(oldBitmap);
}

} // namespace

bool OpenOnyxCall(CWnd* owner, const char* room)
{
    onyx_link::Session session;
    if (!room || !*room || !onyx_link::Describe(room, session)) return false;
    if (s_call) {
        // One call at a time: a call in progress stays until you leave it.
        if (s_call->InCall() || (!_stricmp(s_call->Room().c_str(), room) && s_call->Socket() == session.socket)) {
            s_call->ShowWindow(SW_SHOWNORMAL);
            s_call->SetForegroundWindow();
            return true;
        }
        s_call->DestroyWindow();
    }
    auto* dialog = new COnyxCallDlg(room, session);
    if (!dialog->Create(IDD_ONYXCALL, owner)) {
        delete dialog;
        return false;
    }
    s_call = dialog;
    dialog->ShowWindow(SW_SHOW);
    return true;
}

bool OnyxCallReceive(const void* socket, const ircv3::Message& message)
{
    return s_call && s_call->Socket() == socket && s_call->Receive(message);
}

namespace onyx_frame {

Bytes Key(const Bytes& master, uint32_t stream, bool outbound)
{
    return FrameKey(master, stream, outbound);
}

Bytes Pack(uint32_t stream, uint32_t sequence, uint64_t timestamp, uint8_t kind, const uint8_t* payload,
           size_t size, const Bytes& key)
{
    return ::Pack(stream, sequence, timestamp, kind, payload, size, key);
}

bool Unpack(const uint8_t* packet, size_t length, const Bytes& key, Frame& frame)
{
    ::Frame found;
    if (!::Unpack(packet, length, key, found)) return false;
    frame.stream = found.stream;
    frame.sequence = found.sequence;
    frame.kind = found.kind;
    frame.payload = found.payload;
    frame.size = found.size;
    return true;
}

} // namespace onyx_frame

#else

bool OpenOnyxCall(CWnd*, const char*) { return false; }
bool OnyxCallReceive(const void*, const ircv3::Message&) { return false; }

namespace onyx_frame {
Bytes Key(const Bytes&, uint32_t, bool) { return {}; }
Bytes Pack(uint32_t, uint32_t, uint64_t, uint8_t, const uint8_t*, size_t, const Bytes&) { return {}; }
bool Unpack(const uint8_t*, size_t, const Bytes&, Frame&) { return false; }
} // namespace onyx_frame

#endif
