#pragma once

#include <QByteArray>
#include <QString>

// Provider entries for the coding agents. The token is never part of the entry itself,
// it lives in the environment variable LLAMA_SHARE_TOKEN.
namespace agentconfig {

inline constexpr char TokenVariable[] = "LLAMA_SHARE_TOKEN";
inline constexpr char ProviderId[] = "llama-share";

struct Provider {
    QString baseUrl;
    QString model;
    int contextTokens = 0;
    int maxOutputTokens = 0;
};

QString pi(const Provider &provider);     // ~/.pi/agent/models.json
QString ohMyPi(const Provider &provider); // ~/.omp/agent/models.yml

// Command that sets the token for the current terminal, and with permanent for all future ones too.
QString powerShellTokenCommand(const QByteArray &token, bool permanent = false);

} // namespace agentconfig
