#pragma once

#include <QJsonArray>
#include <QString>

#include <vector>

struct IceServerEntry {
    QString host;
    quint16 port = 3478;
    bool turn = false;
    QString username;
    QString password;
};

struct IceConfig {
    std::vector<IceServerEntry> servers;
    bool relayOnly = false; // allow TURN paths only

    bool hasTurn() const;

    // stun:host[:port] or turn:host[:port][?transport=udp]. libjuice only speaks TURN
    // over UDP, so turns: and transport=tcp are skipped (returns false).
    bool addUrl(const QString &url, const QString &username = {}, const QString &password = {});

    // iceServers list in W3C format, as delivered by Cloudflare.
    void addServers(const QJsonArray &iceServers);
};

inline constexpr char DefaultStunUrl[] = "stun:stun.cloudflare.com:3478";
