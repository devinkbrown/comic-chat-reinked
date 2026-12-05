// SPDX-License-Identifier: AGPL-3.0-or-later
#include "onyx_vault.h"
#include <QCryptographicHash>
#include <QDir>
#include <QStandardPaths>
#include <algorithm>
#include <cstring>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <wincred.h>
#elif defined(COMIC_CHAT_HAS_LIBSECRET)
#pragma push_macro("signals")
#undef signals
#include <libsecret/secret.h>
#pragma pop_macro("signals")
#include <thread>
#include <condition_variable>
#elif defined(Q_OS_MACOS)
#include <Security/Security.h>
#include <memory>
#endif

namespace onyx {
namespace {
constexpr size_t blobSize = 100;
struct SealedRecord {
    std::array<quint8, blobSize> bytes{};
    ~SealedRecord() {
        volatile quint8 *p = bytes.data();
        for (size_t i = 0; i < bytes.size(); ++i)
            p[i] = 0;
    }
};
struct Root {
    std::array<quint8, 32> bytes{};
    ~Root() {
        volatile quint8 *p = bytes.data();
        for (size_t i = 0; i < bytes.size(); ++i)
            p[i] = 0;
    }
};
#if defined(Q_OS_WIN)
QString windowsTarget(const QByteArray &tag) { return "ComicChat/OnyxDevice/v1/" + QString::fromLatin1(tag); }
VaultStatus readSecret(const QByteArray &tag, SealedRecord &record) {
    const auto key = windowsTarget(tag).toStdWString();
    PCREDENTIALW value = nullptr;
    if (!CredReadW(key.c_str(), CRED_TYPE_GENERIC, 0, &value))
        return GetLastError() == ERROR_NOT_FOUND ? VaultStatus::missing : VaultStatus::unavailable;
    const bool good = value->CredentialBlob && value->CredentialBlobSize == record.bytes.size();
    if (good)
        std::memcpy(record.bytes.data(), value->CredentialBlob, record.bytes.size());
    if (value->CredentialBlob)
        SecureZeroMemory(value->CredentialBlob, value->CredentialBlobSize);
    CredFree(value);
    return good ? VaultStatus::ready : VaultStatus::damaged;
}
bool writeSecret(const QByteArray &tag, SealedRecord &data) {
    auto key = windowsTarget(tag).toStdWString();
    CREDENTIALW value{};
    value.Type = CRED_TYPE_GENERIC;
    value.TargetName = key.data();
    value.Persist = CRED_PERSIST_LOCAL_MACHINE;
    value.CredentialBlob = data.bytes.data();
    value.CredentialBlobSize = DWORD(data.bytes.size());
    return CredWriteW(&value, 0) != FALSE;
}
bool removeSecret(const QByteArray &tag) {
    return CredDeleteW(windowsTarget(tag).toStdWString().c_str(), CRED_TYPE_GENERIC, 0) != FALSE;
}
#elif defined(COMIC_CHAT_HAS_LIBSECRET)
struct Deadline {
    GCancellable *cancel = g_cancellable_new();
    std::mutex mutex;
    std::condition_variable wake;
    bool done = false;
    std::thread timer{[this] {
        std::unique_lock lock(mutex);
        if (!wake.wait_for(lock, std::chrono::seconds(15), [this] { return done; }))
            g_cancellable_cancel(cancel);
    }};
    ~Deadline() {
        {
            std::lock_guard lock(mutex);
            done = true;
        }
        wake.notify_one();
        timer.join();
        g_object_unref(cancel);
    }
};
const SecretSchema schema = {
    "org.comicchat.OnyxDevice",
    SECRET_SCHEMA_NONE,
    {{"endpoint-account", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}}};
VaultStatus readSecret(const QByteArray &tag, SealedRecord &record) {
    Deadline deadline;
    GError *err = nullptr;
    // Search public metadata first. A locked or duplicated existing record
    // must never be interpreted as permission to manufacture replacement keys.
    GList *matches = secret_password_search_sync(&schema, SECRET_SEARCH_ALL, deadline.cancel, &err,
                                                 "endpoint-account", tag.constData(), nullptr);
    if (err) {
        g_error_free(err);
        return VaultStatus::unavailable;
    }
    if (!matches)
        return VaultStatus::missing;
    if (matches->next) {
        g_list_free_full(matches, g_object_unref);
        return VaultStatus::damaged;
    }
    auto *item = matches->data;
    if (SECRET_IS_ITEM(item) && secret_item_get_locked(SECRET_ITEM(item))) {
        g_list_free_full(matches, g_object_unref);
        return VaultStatus::unavailable;
    }
    SecretValue *value =
        secret_retrievable_retrieve_secret_sync(SECRET_RETRIEVABLE(item), deadline.cancel, &err);
    g_list_free_full(matches, g_object_unref);
    if (err) {
        g_error_free(err);
        return VaultStatus::unavailable;
    }
    if (!value)
        return VaultStatus::unavailable;
    gsize n = 0;
    const auto *bytes = secret_value_get(value, &n);
    const bool good = bytes && n == record.bytes.size();
    if (good)
        std::memcpy(record.bytes.data(), bytes, n);
    secret_value_unref(value);
    return good ? VaultStatus::ready : VaultStatus::damaged;
}
bool writeSecret(const QByteArray &tag, SealedRecord &data) {
    auto *value = secret_value_new(reinterpret_cast<const char *>(data.bytes.data()), data.bytes.size(),
                                   "application/octet-stream");
    Deadline deadline;
    GError *err = nullptr;
    const bool ok = secret_password_store_binary_sync(&schema, SECRET_COLLECTION_DEFAULT,
                                                      "Comic Chat Onyx device", value, deadline.cancel, &err,
                                                      "endpoint-account", tag.constData(), nullptr);
    secret_value_unref(value);
    if (err)
        g_error_free(err);
    return ok;
}
bool removeSecret(const QByteArray &tag) {
    Deadline deadline;
    GError *err = nullptr;
    const bool ok = secret_password_clear_sync(&schema, deadline.cancel, &err, "endpoint-account",
                                               tag.constData(), nullptr);
    if (err)
        g_error_free(err);
    return ok;
}
#elif defined(Q_OS_MACOS)
// The login keychain, as a generic password kept to this Mac.
struct CfRelease {
    void operator()(CFTypeRef ref) const {
        if (ref)
            CFRelease(ref);
    }
};
using CfHandle = std::unique_ptr<const void, CfRelease>;
CFMutableDictionaryRef keychainQuery(const QByteArray &tag) {
    auto *query = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CfHandle service(CFStringCreateWithCString(nullptr, "ComicChat/OnyxDevice/v1", kCFStringEncodingUTF8));
    CfHandle account(CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8 *>(tag.constData()), tag.size(),
                                             kCFStringEncodingASCII, false));
    CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query, kSecAttrService, service.get());
    CFDictionarySetValue(query, kSecAttrAccount, account.get());
    return query;
}
VaultStatus readSecret(const QByteArray &tag, SealedRecord &record) {
    CfHandle owner(keychainQuery(tag));
    auto query = static_cast<CFMutableDictionaryRef>(const_cast<void *>(owner.get()));
    CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef found = nullptr;
    const OSStatus status = SecItemCopyMatching(query, &found);
    CfHandle result(found);
    if (status == errSecItemNotFound)
        return VaultStatus::missing;
    if (status != errSecSuccess || !found || CFGetTypeID(found) != CFDataGetTypeID())
        return VaultStatus::unavailable;
    const auto data = static_cast<CFDataRef>(found);
    const bool good = size_t(CFDataGetLength(data)) == record.bytes.size();
    if (good)
        std::memcpy(record.bytes.data(), CFDataGetBytePtr(data), record.bytes.size());
    return good ? VaultStatus::ready : VaultStatus::damaged;
}
bool writeSecret(const QByteArray &tag, SealedRecord &data) {
    CfHandle owner(keychainQuery(tag));
    auto query = static_cast<CFMutableDictionaryRef>(const_cast<void *>(owner.get()));
    SecItemDelete(query);
    CfHandle bytes(CFDataCreate(nullptr, data.bytes.data(), CFIndex(data.bytes.size())));
    CFDictionarySetValue(query, kSecValueData, bytes.get());
    CFDictionarySetValue(query, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
    return SecItemAdd(query, nullptr) == errSecSuccess;
}
bool removeSecret(const QByteArray &tag) {
    CfHandle owner(keychainQuery(tag));
    return SecItemDelete(static_cast<CFDictionaryRef>(owner.get())) == errSecSuccess;
}
#else
VaultStatus readSecret(const QByteArray &, SealedRecord &) { return VaultStatus::unavailable; }
bool writeSecret(const QByteArray &, SealedRecord &) { return false; }
bool removeSecret(const QByteArray &) { return false; }
#endif
QByteArray scopeDigest(const VaultScope &s) {
    auto host = s.host.toLower(), server = s.server.toLower(), account = s.account.toLower();
    if (host.isEmpty() || host.size() > 255 || host.contains('\0') || server.isEmpty() ||
        server.size() > 255 || server.contains('\0') || account.isEmpty() || account.size() > 64 ||
        account.contains('\0') || !s.port)
        return {};
    if (host.endsWith('.'))
        host.chop(1);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &f :
         {QByteArray("Comic Chat ODD1 vault v1"), host, QByteArray::number(s.port), server, account}) {
        hash.addData(f);
        hash.addData(QByteArrayView("\0", 1));
    }
    return hash.result();
}
} // namespace
DeviceLease::~DeviceLease() = default;
std::shared_ptr<DeviceLease> DeviceLease::acquire(const VaultScope &scope, VaultIntent intent,
                                                  const QByteArray &expectedId) {
    auto lease = std::shared_ptr<DeviceLease>(new DeviceLease);
    const auto digest = scopeDigest(scope);
    if (digest.size() != 32)
        return lease;
    lease->target = digest.toHex();
    const auto stateRoot = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (stateRoot.isEmpty())
        return lease;
    QDir locks(stateRoot + "/ComicChat/OnyxDeviceLocks");
    if (!locks.mkpath("."))
        return lease;
    lease->lock = std::make_unique<QLockFile>(locks.filePath(QString::fromLatin1(lease->target) + ".lock"));
    lease->lock->setStaleLockTime(0);
    if (!lease->lock->tryLock()) {
        lease->result = VaultStatus::locked;
        return lease;
    }
    SealedRecord blob;
    auto result = readSecret(lease->target, blob);
    if (result != VaultStatus::ready && (result != VaultStatus::missing || intent != VaultIntent::enroll)) {
        lease->result = result;
        return lease;
    }
    std::array<quint8, 32> binding{};
    std::memcpy(binding.data(), digest.constData(), binding.size());
    Root root;
    if (result == VaultStatus::missing) {
        if (!cc_ogc_random(root.bytes.data(), root.bytes.size()))
            return lease;
        std::memcpy(blob.bytes.data(), "CCOGCV01", 8);
        std::copy(binding.begin(), binding.end(), blob.bytes.begin() + 9);
        std::copy(root.bytes.begin(), root.bytes.end(), blob.bytes.begin() + 41);
    } else {
        if (std::memcmp(blob.bytes.data(), "CCOGCV01", 8) != 0 || blob.bytes[8] > 1 ||
            !std::equal(binding.begin(), binding.end(), blob.bytes.begin() + 9)) {
            lease->result = VaultStatus::damaged;
            return lease;
        }
        std::copy_n(blob.bytes.begin() + 41, 32, root.bytes.begin());
    }
    auto device = std::make_unique<Device>(scope.account, root.bytes, binding);
    if (!device->valid()) {
        lease->result = VaultStatus::damaged;
        return lease;
    }
    const auto &id = device->identity().id;
    if (result == VaultStatus::missing) {
        std::memcpy(blob.bytes.data() + 73, id.constData(), 27);
        if (!writeSecret(lease->target, blob))
            return lease;
        SealedRecord stored;
        if (readSecret(lease->target, stored) != VaultStatus::ready || stored.bytes != blob.bytes)
            return lease;
    } else if (std::memcmp(blob.bytes.data() + 73, id.constData(), 27) != 0) {
        lease->result = VaultStatus::damaged;
        return lease;
    }
    if (intent == VaultIntent::retire && expectedId != id) {
        lease->result = VaultStatus::damaged;
        return lease;
    }
    if (blob.bytes[8] && intent != VaultIntent::retire) {
        if (intent == VaultIntent::inspect)
            lease->identity = std::move(device);
        lease->result = VaultStatus::retiring;
        return lease;
    }
    if (intent == VaultIntent::retire && !blob.bytes[8]) {
        blob.bytes[8] = 1;
        if (!writeSecret(lease->target, blob))
            return lease;
    }
    lease->mayRetire = intent == VaultIntent::retire;
    lease->identity = std::move(device);
    lease->result = VaultStatus::ready;
    return lease;
}
bool DeviceLease::finishRetirement(const QByteArray &confirmedId) {
    if (!mayRetire || !identity || confirmedId != identity->identity().id || !removeSecret(target))
        return false;
    identity.reset();
    mayRetire = false;
    result = VaultStatus::missing;
    return true;
}
} // namespace onyx
