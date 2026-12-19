#pragma once

#include <QByteArray>
#include <QString>

// Checks a guest's chat request and rebuilds it from allowed fields.
// Fields that are not allowed (such as llama.cpp server extensions) are dropped,
// forbidden content (media, a different model) results in an error.
struct FilterResult {
    QByteArray body;      // valid if status == 0
    bool stream = false;
    int status = 0;
    QString code;
    QString message;

    bool ok() const { return status == 0; }
};

FilterResult filterChatRequest(const QByteArray &body, const QString &sharedModel,
                               int maxOutputTokens);

// false if brackets are nested deeper than limit. Check before parsing foreign JSON.
bool jsonDepthOk(const QByteArray &body, int limit);
