// Network transport used by the classic IRC protocol and the native MFC loopback test.
#pragma once
#include "../../armortls/armor_tls.h"

class CClassicIrcTransport : public CAsyncSocket {
public:
    ~CClassicIrcTransport() override;
    BOOL QueueLine(const char* line);
    void ConfigureTransport(LPCSTR hostname, BOOL requireTls);
    // Call after ConfigureTransport. certificatePath names a PEM file with the
    // client certificate and its unencrypted key; allowUnverified accepts any
    // server certificate (the connection then never counts as verified TLS).
    // pinnedFingerprint, when set, names the SHA-256 of the only server
    // certificate to accept in place of CA verification; a match is verified TLS.
    void ConfigureTlsIdentity(LPCSTR certificatePath, BOOL allowUnverified, LPCSTR pinnedFingerprint = nullptr);
    // Parses 64 hex digits, optionally separated by colons, spaces or dashes.
    static bool ParseFingerprint(LPCSTR text, uint8_t (&digest)[32]);
    // The certificate presented when it did not match the pinned fingerprint.
    CString PinMismatch() const { return m_pinMismatch; }
    bool HasClientIdentity() const { return !m_clientCertificatePath.IsEmpty(); }
    bool UnverifiedTls() const { return m_tlsReady && m_tlsRequired && m_tlsUnverified; }
    // SHA-256 fingerprints as colon-separated hex, empty when unknown.
    CString ServerFingerprint() const;
    // "TLS 1.3, X25519MLKEM768 (post-quantum), AES-256-GCM" once negotiated.
    CString TlsProtection() const;
    bool PostQuantum() const;
    CString ClientFingerprint() const { return m_clientFingerprint; }
    void DispatchWriteError();
    void TlsTimeout();
    void Close() override;
    void OnSend(int error) override;
    void OnReceive(int error) override;
    static bool ArmorAvailable();

protected:
    virtual const char* CreateTlsClient(cc_armor_client** client, LPCSTR host);
    // The window that owns this connection's timers.
    virtual CWnd* TimerWindow() { return AfxGetMainWnd(); }
    virtual void OnTransportReady() = 0;
    virtual void ReceivePlain(const unsigned char* bytes, size_t length) = 0;
    void BeginTransport();
    void FailWrite(int error);
    void ResetTransport();
    UINT TransportGeneration() const { return m_transportGeneration; }
    bool HasQueuedOutput() const { return m_outputSize!=0; }
    LPCSTR TlsHostname() const { return m_tlsHostname; }
    bool VerifiedTls() const { return m_tlsReady && m_tlsRequired && !m_tlsUnverified; }
    bool TlsFailed() const { return m_tlsFailure || (m_tlsRequired && !m_tlsReady && m_hSocket != INVALID_SOCKET); }

private:
    bool QueueWire(const void* bytes, size_t length);
    void ResetTls();
    void FailTls();
    void ReceiveTransport();
    CString m_tlsHostname;
    CString m_clientCertificatePath;
    CString m_clientFingerprint;
    bool m_tlsUnverified = false;
    bool m_hasPin = false;
    bool m_pinInvalid = false;
    uint8_t m_pin[32] = {};
    CString m_pinMismatch;
    bool ApplyTlsIdentity();
    cc_armor_client* m_tls = nullptr;
    bool m_tlsRequired = false;
    bool m_tlsReady = false;
    bool m_tlsFailure = false;
    bool m_receiving = false;
    bool m_receiveAgain = false;
    UINT m_transportGeneration = 0;
    void ClearOutput();
    BOOL DrainOutput();

    // A full queue closes this connection rather than dropping part of a command.
    char m_pendingOutput[64 * 1024];
    size_t m_outputHead = 0;
    size_t m_outputSize = 0;
    bool m_writeBlocked = false;
    int m_writeError = 0;
};
