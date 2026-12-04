// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_group.h"
#include <QLockFile>
#include <memory>
namespace onyx {
struct VaultScope {
    QByteArray host;
    quint16 port;
    QByteArray server, account;
    bool operator==(const VaultScope &) const = default;
};
enum class VaultIntent { inspect, enroll, retire };
enum class VaultStatus { ready, missing, unavailable, locked, damaged, retiring };
// One per-user, cross-process lease remains held over the server round-trip.
// Acquire on a worker. Retire locally only after an authenticated remote DEL
// and a complete new LIST proving this exact id absent. Destruction releases
// the lease but preserves any key awaiting remote confirmation.
class DeviceLease {
  public:
    static std::shared_ptr<DeviceLease> acquire(const VaultScope &, VaultIntent,
                                                const QByteArray &expectedId = {});
    ~DeviceLease();
    VaultStatus status() const { return result; }
    const Device *device() const { return identity.get(); }
    bool finishRetirement(const QByteArray &confirmedId);

  private:
    DeviceLease() = default;
    std::unique_ptr<QLockFile> lock;
    std::unique_ptr<Device> identity;
    QByteArray target;
    VaultStatus result = VaultStatus::unavailable;
    bool mayRetire = false;
};
} // namespace onyx
