// Network transport used by the classic IRC protocol and the native MFC loopback test.
#pragma once
#include "../armortls/armor_tls.h"

class CClassicIrcTransport : public CAsyncSocket {
public:
    ~CClassicIrcTransport() override;
    BOOL QueueLine(const char* line);
    void ConfigureTransport(LPCSTR hostname, BOOL requireTls);
    void DispatchWriteError();
    void TlsTimeout();
    void Close() override;
    void OnSend(int error) override;
    void OnReceive(int error) override;
    static bool ArmorAvailable();

protected:
    virtual const char* CreateTlsClient(cc_armor_client** client, LPCSTR host);
    virtual void OnTransportReady() = 0;
    virtual void ReceivePlain(const unsigned char* bytes, size_t length) = 0;
    void BeginTransport();
    void FailWrite(int error);
    void ResetTransport();
    UINT TransportGeneration() const { return m_transportGeneration; }
    bool HasQueuedOutput() const { return m_outputSize!=0; }
    LPCSTR TlsHostname() const { return m_tlsHostname; }
    bool VerifiedTls() const { return m_tlsReady && m_tlsRequired; }
    bool TlsFailed() const { return m_tlsFailure || (m_tlsRequired && !m_tlsReady && m_hSocket != INVALID_SOCKET); }

private:
    bool QueueWire(const void* bytes, size_t length);
    void ResetTls();
    void FailTls();
    void ReceiveTransport();
    CString m_tlsHostname;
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
