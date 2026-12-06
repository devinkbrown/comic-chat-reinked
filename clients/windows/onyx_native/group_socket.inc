// Included after the native device bridge declaration in ircsock.cpp.
// Production builds ship with protected composition disabled pending acceptance.
#ifdef COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
#include "group_wire.h"
#endif
void CIrcSocket::ShowProtectedRoom(CWnd *owner, const char *name) {
#ifdef COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
    if (name && AttachNativeReview(owner))
        cc_review_group_present(m_nativeReview, name);
#else
    (void)owner;
    (void)name;
#endif
}
int CIrcSocket::GroupOperation(UINT generation, int operation, const char *room, const char *line,
                               size_t size) {
#ifdef COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
    if (!CanReviewDevices() || !m_nativeReview || TransportGeneration() != generation || !room)
        return 0;
    if (!HasQueuedOutput())
        m_groupQueued = false;
    const bool capable = m_capabilities->enabled("message-tags") && m_capabilities->enabled("account-tag") &&
                         m_capabilities->enabled("account-notify") && m_capabilities->enabled("onyx/e2ee");
    const bool required = m_roomPolicies->encryption(room) == ircv3::RoomEncryption::required;
    if (operation == group_state)
        return group_authenticated | (capable ? group_capable : 0) | (required ? group_required : 0);
    if (operation == group_cancel_queue) {
        if (m_groupQueued && HasQueuedOutput())
            FailWrite(WSAEACCES);
        return true;
    }
    auto sendCommands = [&](const auto &list) {
        if (list.empty())
            return false;
        for (const auto &cmd : list)
            if (!CClassicIrcTransport::QueueLine((cmd + "\r\n").c_str()))
                return false;
        return true;
    };
    if (operation == group_request_caps)
        return sendCommands(m_capabilities->request_group_features());
    if (!capable)
        return false;
    if (operation == group_hold_policy) {
        m_roomPolicies->hold_policy_change(room);
        return true;
    }
    if (operation == group_read_policy)
        return sendCommands(m_roomPolicies->finish_policy_change(room));
    if (!line || !size || size > 8192)
        return false;
    const std::string_view raw(line, size);
    if (raw.find_first_of("\r\n\0", 0, 3) != raw.npos)
        return false;
    const auto m = ircv3::parse(raw);
    if (!m || !m->prefix.empty())
        return false;
    const auto &p = m->parameters;
    auto write = [&] {
        return CClassicIrcTransport::QueueLine((std::string(raw) + "\r\n").c_str()) != FALSE;
    };
    if (operation == group_command && m->tags.empty()) {
        if (m->command == "E2EEKEY" && p.size() == 2 && p[0] == "LIST")
            return SendDeviceCommand(this, generation, line, size);
        if (m->command == "IRCX" && p.empty())
            return write();
        if (m->command == "CREATE" && p.size() == 1 && !p[0].empty() && p[0][0] == '#' &&
            p[0].size() <= 128 && p[0].find_first_of(" ,:") == p[0].npos)
            return write();
        if (m->command == "PING" && p.size() == 1 &&
            (p[0].starts_with("cc-group-") || p[0].starts_with("cc-policy-")))
            return write();
        if (p.empty() || p[0] != room)
            return false;
        if ((m->command == "NAMES" || m->command == "MODE") && p.size() == 1)
            return write();
        if (m->command == "WHO" && p.size() == 2 && p[1].starts_with("%tcnfa,") && p[1].size() > 7 &&
            p[1].find_first_not_of("0123456789", 7) == p[1].npos)
            return write();
        if (m->command == "PROP" && p.size() == 3 && p[1] == "encryption-policy" && p[2] == "required")
            return m_roomPolicies->outbound(raw) && write();
        return false;
    }
    if (operation != group_sealed || !required || p.empty() || p[0] != room)
        return false;
    // Only the reviewed group engine owns this callback. The original raw IRC
    // writer never gains a route around its plaintext room policy.
    if (!classic_onyx::protectedFrame(*m, room))
        return false;
    if (!write())
        return false;
    m_groupQueued = HasQueuedOutput();
    return true;
#else
    (void)generation;
    (void)operation;
    (void)room;
    (void)line;
    (void)size;
    return 0;
#endif
}
