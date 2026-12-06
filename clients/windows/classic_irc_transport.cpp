#include "stdafx.h"
#include "resource.h"
#include "classic_irc_transport.h"
#include <ctime>
#include <new>
#include <vector>
#ifdef COMIC_CHAT_HAS_ARMORTLS
#include <wincrypt.h>
#ifndef _WIN64
#error Upstream ArmorTLS requires a 64-bit target.
#endif
#endif

bool CClassicIrcTransport::ArmorAvailable() {
#ifdef COMIC_CHAT_HAS_ARMORTLS
    return true;
#else
    return false;
#endif
}

CClassicIrcTransport::~CClassicIrcTransport() { ResetTransport(); }

void CClassicIrcTransport::ResetTransport() {
    ResetTls();
    ClearOutput();
    m_tlsFailure = false;
}

void CClassicIrcTransport::ClearOutput() {
    if (m_outputSize) SecureZeroMemory(m_pendingOutput, sizeof(m_pendingOutput));
    m_outputHead = m_outputSize = 0;
    m_writeBlocked = false;
    m_writeError = 0;
}

void CClassicIrcTransport::Close() {
    // This entry point releases the handle synchronously. On an idle healthy
    // connection send close_notify before handing the handle back to Winsock.
    #ifdef COMIC_CHAT_HAS_ARMORTLS
    if (m_tls && m_tlsReady && !m_outputSize && !m_writeBlocked && m_hSocket != INVALID_SOCKET) {
        cc_armor_output out{};
        if (!cc_armor_close(m_tls, &out) && out.wire.size)
            Send(out.wire.data, static_cast<int>(out.wire.size));
    }
#endif
    ResetTls();
    ClearOutput();
    CAsyncSocket::Close();
}

void CClassicIrcTransport::FailWrite(int error) {
    if (m_tlsRequired && !m_tlsReady) m_tlsFailure = true;
    ResetTls();
    Close();
    // Protocol callers may still be iterating a query or room. The application's
    // existing idle callback performs UI teardown after those callers return.
    m_writeError = error;
}

void CClassicIrcTransport::DispatchWriteError() {
    if (m_writeError) {
        const int error = m_writeError;
        m_writeError = 0;
        OnClose(error);
    }
}

BOOL CClassicIrcTransport::QueueLine(const char* line) {
    if (m_hSocket == INVALID_SOCKET) return FALSE;
    const size_t length = strlen(line);
    if (!m_tlsRequired) return QueueWire(line, length);
    if (!m_tlsReady || !m_tls) return FALSE;
#ifdef COMIC_CHAT_HAS_ARMORTLS
    cc_armor_output out{};
    if (length > 16384 || cc_armor_send(m_tls, {reinterpret_cast<const uint8_t*>(line), length}, &out)) {
        FailTls();
        return FALSE;
    }
    return QueueWire(out.wire.data, out.wire.size);
#else
    return FALSE;
#endif
}

bool CClassicIrcTransport::QueueWire(const void* buffer, size_t length) {
    if (!length) return true;
    const char* line = static_cast<const char*>(buffer);
    const size_t capacity = sizeof(m_pendingOutput);
    if (length > capacity - m_outputSize) {
        FailWrite(WSAENOBUFS);
        return FALSE;
    }
    const size_t tail = (m_outputHead + m_outputSize) % capacity;
    const size_t first = min(length, capacity - tail);
    memcpy(m_pendingOutput + tail, line, first);
    memcpy(m_pendingOutput, line + first, length - first);
    m_outputSize += length;
    return m_writeBlocked || DrainOutput();
}

BOOL CClassicIrcTransport::DrainOutput() {
    while (m_outputSize) {
        const size_t contiguous = min(m_outputSize, sizeof(m_pendingOutput) - m_outputHead);
        // The fixed queue bounds the conversion to the Winsock length type.
        const int written = Send(m_pendingOutput + m_outputHead, static_cast<int>(contiguous));
        if (written == SOCKET_ERROR) {
            const int error = GetLastError();
            if (error == WSAEWOULDBLOCK) {
                m_writeBlocked = true;
                return TRUE;
            }
            FailWrite(error);
            return FALSE;
        }
        if (written == 0) {
            FailWrite(WSAECONNRESET);
            return FALSE;
        }
        SecureZeroMemory(m_pendingOutput + m_outputHead, written);
        m_outputHead = (m_outputHead + written) % sizeof(m_pendingOutput);
        m_outputSize -= written;
    }
    m_outputHead = 0;
    return TRUE;
}

void CClassicIrcTransport::OnSend(int error) {
    if (m_hSocket == INVALID_SOCKET) return;
    if (error) {
        FailWrite(error);
        return;
    }
    m_writeBlocked = false;
    DrainOutput();
}

void CClassicIrcTransport::ConfigureTransport(LPCSTR hostname, BOOL requireTls) {
    ClearOutput();
    ResetTls();
    m_tlsFailure = false;
    m_tlsHostname = hostname;
    m_tlsRequired = requireTls != FALSE;
    m_clientCertificatePath.Empty();
    m_tlsUnverified = m_hasPin = m_pinInvalid = false;
    m_pinMismatch.Empty();
}

bool CClassicIrcTransport::ParseFingerprint(LPCSTR text, uint8_t (&digest)[32]) {
    size_t count = 0;
    for (; text && *text; ++text) {
        const char c = *text;
        if (c == ':' || c == ' ' || c == '-' || c == '\t') continue;
        int value;
        if (c >= '0' && c <= '9') value = c - '0';
        else if (c >= 'a' && c <= 'f') value = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') value = c - 'A' + 10;
        else return false;
        if (count >= 64) return false;
        digest[count / 2] = static_cast<uint8_t>(count % 2 ? (digest[count / 2] | value) : value << 4);
        ++count;
    }
    return count == 64;
}

void CClassicIrcTransport::ConfigureTlsIdentity(LPCSTR certificatePath, BOOL allowUnverified, LPCSTR pinnedFingerprint) {
    m_clientCertificatePath = certificatePath ? certificatePath : "";
    m_hasPin = pinnedFingerprint && *pinnedFingerprint;
    m_pinInvalid = m_hasPin && !ParseFingerprint(pinnedFingerprint, m_pin);
    // A pinned certificate is verified, so it overrides accepting invalid ones.
    m_tlsUnverified = m_tlsRequired && allowUnverified != FALSE && !m_hasPin;
}

namespace {
CString HexFingerprint(const uint8_t (&digest)[32]) {
    CString text;
    for (size_t i = 0; i < sizeof(digest); ++i) {
        CString part;
        part.Format(i ? ":%02X" : "%02X", digest[i]);
        text += part;
    }
    return text;
}
}

CString CClassicIrcTransport::ServerFingerprint() const {
#ifdef COMIC_CHAT_HAS_ARMORTLS
    uint8_t digest[32];
    if (m_tls && cc_armor_peer_fingerprint(m_tls, digest) == 1) return HexFingerprint(digest);
#endif
    return {};
}

CString CClassicIrcTransport::TlsProtection() const {
#ifdef COMIC_CHAT_HAS_ARMORTLS
    uint16_t group = 0, suite = 0;
    if (m_tls && cc_armor_session_info(m_tls, &group, &suite) == 1) {
        const char* text = cc_armor_describe(group, suite);
        return text ? CString(text) : CString("TLS 1.3");
    }
#endif
    return {};
}

bool CClassicIrcTransport::PostQuantum() const {
#ifdef COMIC_CHAT_HAS_ARMORTLS
    uint16_t group = 0, suite = 0;
    return m_tls && cc_armor_session_info(m_tls, &group, &suite) == 1 && group == 0x11EC;
#else
    return false;
#endif
}

// Loads the client identity and the unverified mode into a new ArmorTLS client.
bool CClassicIrcTransport::ApplyTlsIdentity() {
    m_clientFingerprint.Empty();
#ifdef COMIC_CHAT_HAS_ARMORTLS
    if (m_pinInvalid) return false;
    // A pin replaces the CA check; ReceiveTransport compares the fingerprint.
    if ((m_tlsUnverified || m_hasPin) && cc_armor_allow_unverified(m_tls)) return false;
    if (m_clientCertificatePath.IsEmpty()) return true;
    HANDLE file = CreateFileA(m_clientCertificatePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    std::vector<uint8_t> pem;
    DWORD read = 0;
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 256 * 1024;
    if (ok) {
        pem.resize(static_cast<size_t>(size.QuadPart));
        ok = ReadFile(file, pem.data(), static_cast<DWORD>(pem.size()), &read, nullptr) && read == pem.size();
    }
    CloseHandle(file);
    uint8_t digest[32];
    ok = ok && !cc_armor_set_client_identity(m_tls, {pem.data(), pem.size()}, digest);
    if (!pem.empty()) SecureZeroMemory(pem.data(), pem.size());
    if (ok) m_clientFingerprint = HexFingerprint(digest);
    return ok;
#else
    return false;
#endif
}

void CClassicIrcTransport::ResetTls() {
    if (m_tls) {
        if (CWnd* wnd = TimerWindow()) wnd->KillTimer(ID_ARMOR_HANDSHAKE);
#ifdef COMIC_CHAT_HAS_ARMORTLS
        cc_armor_destroy(m_tls);
#endif
        m_tls = nullptr;
    }
    m_tlsReady = false;
    ++m_transportGeneration;
}

const char* CClassicIrcTransport::CreateTlsClient(cc_armor_client** client, LPCSTR host) {
#ifdef COMIC_CHAT_HAS_ARMORTLS
    HCERTSTORE store = CertOpenSystemStoreA(0, "ROOT");
    if (!store) return "WindowsRootStore";
    PCCERT_CONTEXT cert = nullptr;
    const char* result = "WindowsRootStore";
    try {
        std::vector<std::vector<uint8_t>> certificates;
        while ((cert = CertEnumCertificatesInStore(store, cert)) != nullptr)
            certificates.emplace_back(cert->pbCertEncoded, cert->pbCertEncoded + cert->cbCertEncoded);
        std::vector<cc_armor_bytes> roots;
        for (const auto& der : certificates) roots.push_back({der.data(), der.size()});
        result = cc_armor_create(client, {reinterpret_cast<const uint8_t*>(host), strlen(host)},
                                 roots.data(), roots.size(), std::time(nullptr), 1);
    } catch (const std::bad_alloc&) {
        result = "OutOfMemory";
    }
    if (cert) CertFreeCertificateContext(cert);
    CertCloseStore(store, 0);
    return result;
#else
    (void)client;
    (void)host;
    return "ArmorTLSRequires64Bit";
#endif
}

void CClassicIrcTransport::FailTls() {
    m_tlsFailure = true;
    FailWrite(WSAECONNABORTED);
}

void CClassicIrcTransport::TlsTimeout() {
    if (m_tls && !m_tlsReady) FailTls();
}

void CClassicIrcTransport::ReceiveTransport() {
    unsigned char buffer[16384];
    const int count = Receive(buffer, sizeof(buffer));
    if (count == SOCKET_ERROR) {
        const int error = GetLastError();
        if (error != WSAEWOULDBLOCK) FailWrite(error);
        return;
    }
    if (!count) { FailWrite(WSAECONNRESET); return; }
    if (!m_tlsRequired) { ReceivePlain(buffer, count); return; }
    cc_armor_output out{};
#ifdef COMIC_CHAT_HAS_ARMORTLS
    if (!m_tls || cc_armor_receive(m_tls, {buffer, size_t(count)}, &out)) { FailTls(); return; }
    if (!QueueWire(out.wire.data, out.wire.size)) return;
    // Protocol callbacks may send a reply and invalidate Armor's borrowed output.
    std::vector<uint8_t> plain;
    if (out.plain.size) plain.assign(out.plain.data, out.plain.data + out.plain.size);
    const UINT generation = m_transportGeneration;
    if (out.ready && !m_tlsReady) {
        uint8_t presented[32];
        if (m_hasPin && (cc_armor_peer_fingerprint(m_tls, presented) != 1 || memcmp(presented, m_pin, sizeof(m_pin)))) {
            m_pinMismatch = ServerFingerprint();
            if (m_pinMismatch.IsEmpty()) m_pinMismatch = "unknown";
            FailTls();
            return;
        }
        m_tlsReady = true;
        if (CWnd* wnd = TimerWindow()) wnd->KillTimer(ID_ARMOR_HANDSHAKE);
        OnTransportReady();
    }
    if (generation != m_transportGeneration) return;
    if (!plain.empty()) {
        if (!m_tlsReady) { FailTls(); return; }
        ReceivePlain(plain.data(), plain.size());
    }
    if (generation == m_transportGeneration && out.peer_closed) FailWrite(WSAECONNRESET);
#else
    FailTls();
#endif
}

void CClassicIrcTransport::OnReceive(int error) {
    if (error) { FailWrite(error); return; }
    if (m_receiving) { m_receiveAgain = true; return; }
    m_receiving = true;
    do {
        m_receiveAgain = false;
        try { ReceiveTransport(); }
        catch (const std::bad_alloc&) { FailWrite(WSAENOBUFS); }
    } while (m_receiveAgain && m_hSocket != INVALID_SOCKET);
    m_receiving = false;
}

void CClassicIrcTransport::BeginTransport() {
    if (m_tlsRequired) {
#ifdef COMIC_CHAT_HAS_ARMORTLS
        if (CreateTlsClient(&m_tls, m_tlsHostname) || !ApplyTlsIdentity()) { FailTls(); return; }
        cc_armor_output out{};
        if (cc_armor_start(m_tls, &out)) { FailTls(); return; }
        if (!QueueWire(out.wire.data, out.wire.size)) return;
        if (CWnd* wnd = TimerWindow()) {
            if (!wnd->SetTimer(ID_ARMOR_HANDSHAKE, 30000, nullptr)) FailTls();
        }
#else
        FailTls();
#endif
        return;
    }
    OnTransportReady();
}

