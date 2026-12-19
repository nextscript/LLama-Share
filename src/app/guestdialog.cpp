#include "guestdialog.h"

#include "appcontext.h"
#include "hostsession.h"
#include "theme.h"

#include <QCheckBox>
#include <QLocale>
#include <QMessageBox>
#include <QScrollArea>

using namespace Qt::StringLiterals;
using theme::label;

GuestDialog::GuestDialog(AppContext *context, HostSession *session, const QString &guestId, QWidget *parent)
    : QDialog(parent), m_context(context), m_session(session), m_guest(guestId)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const GuestContext *guest = session->guest(guestId);
    setWindowTitle(guest ? u"%1 (%2)"_s.arg(guest->name(), guest->shortId()) : u"Guest"_s);
    auto *layout = new QVBoxLayout(this);
    layout->setSizeConstraint(QLayout::SetMinimumSize);
    layout->addStrut(400);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);
    m_state = label(QString());
    m_state->setWordWrap(true);
    layout->addWidget(m_state);
    layout->addWidget(theme::line());

    layout->addWidget(theme::heading(u"May use"_s));
    m_model = new QCheckBox(u"Model"_s);
    m_model->setObjectName(u"rightModel"_s);
    m_files = new QCheckBox(u"Exchange files (each one has to be accepted)"_s);
    m_files->setObjectName(u"rightFiles"_s);
    layout->addWidget(m_model);
    layout->addWidget(m_files);
    connect(m_model, &QCheckBox::clicked, this, &GuestDialog::applyRights);
    connect(m_files, &QCheckBox::clicked, this, &GuestDialog::applyRights);

    layout->addWidget(label(u"MCP tools on this computer"_s, "muted"));
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setMinimumHeight(110);
    auto *list = new QWidget;
    list->setObjectName(u"plain"_s);
    area->viewport()->setObjectName(u"plain"_s);
    auto *listLayout = new QVBoxLayout(list);
    listLayout->setContentsMargins(0, 0, 0, 0);
    m_tools = new QVBoxLayout;
    m_tools->setSpacing(6);
    listLayout->addLayout(m_tools);
    m_noTools = label(u"No tools are approved for sharing. This is done per tool under MCP."_s, "muted");
    m_noTools->setWordWrap(true);
    listLayout->addWidget(m_noTools);
    listLayout->addStretch();
    area->setWidget(list);
    layout->addWidget(area, 1);
    layout->addWidget(theme::line());

    layout->addWidget(theme::heading(u"Usage"_s));
    m_stats = label(QString(), "muted");
    m_stats->setWordWrap(true);
    layout->addWidget(m_stats);

    auto *buttons = new QHBoxLayout;
    m_disconnect = theme::button(u"Disconnect"_s, "secondary", "unlink");
    m_disconnect->setToolTip(u"The guest can return with its existing access"_s);
    QPushButton *revoke = theme::button(u"Revoke access…"_s, "danger");
    revoke->setObjectName(u"revoke"_s);
    QPushButton *close = theme::button(u"Close"_s, "secondary");
    close->setDefault(true);
    buttons->addWidget(m_disconnect);
    buttons->addWidget(revoke);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(m_disconnect, &QPushButton::clicked, this, [this] { m_session->disconnectGuest(m_guest); });
    connect(revoke, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, u"Revoke access"_s,
                                  u"The guest is disconnected and needs a new invitation to return. Continue?"_s) == QMessageBox::Yes)
            m_session->revokeGuest(m_guest);
    });
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(session, &HostSession::changed, this, &GuestDialog::refresh, Qt::QueuedConnection);
    connect(&context->mcp, &McpManager::toolsChanged, this, &GuestDialog::refresh, Qt::QueuedConnection);
    refresh();
}

void GuestDialog::applyRights()
{
    GuestContext *guest = m_session->guest(m_guest);
    if (!guest)
        return;
    GuestPermissions rights = guest->permissions();
    rights.model = m_model->isChecked();
    rights.files = m_files->isChecked();
    for (auto it = m_toolBoxes.begin(); it != m_toolBoxes.end(); ++it) {
        if (it.value()->isChecked())
            rights.mcpTools.insert(it.key());
        else
            rights.mcpTools.remove(it.key());
    }
    guest->setPermissions(rights);
}

void GuestDialog::refresh()
{
    const GuestContext *guest = m_session->guest(m_guest);
    if (!guest) {
        close();
        return;
    }
    using State = GuestContext::State;
    QString state;
    switch (guest->state()) {
    case State::Connecting: state = u"Connecting …"_s; break;
    case State::Connected:
        state = guest->path() == PeerLink::Path::Relay ? u"Connected via TURN relay"_s : u"Connected directly"_s;
        break;
    case State::Reconnecting:
        state = u"Connection lost. The slot is reserved until %1."_s.arg(guest->reservedUntil().toLocalTime().toString(u"HH:mm:ss"_s));
        break;
    case State::Disconnected: state = u"Disconnected. The guest can return without a new invitation."_s; break;
    }
    m_state->setText(state);
    theme::setColor(m_state, guest->state() == State::Connected ? theme::Green : theme::Amber);
    const GuestPermissions rights = guest->permissions();
    m_model->setChecked(rights.model);
    m_files->setChecked(rights.files);

    QStringList tools;
    for (const McpServerConfig &server : m_context->mcp.servers()) {
        for (auto it = server.share.begin(); it != server.share.end(); ++it)
            tools.append(McpManager::toolId(server.id, it.key()));
    }
    theme::syncRows(m_tools, m_toolBoxes, tools, [this](const QString &id) {
        auto *box = new QCheckBox(QString(id).replace(u'&', u"&&"_s));
        box->setObjectName(u"rightTool"_s);
        connect(box, &QCheckBox::clicked, this, &GuestDialog::applyRights);
        return box;
    });
    for (auto it = m_toolBoxes.begin(); it != m_toolBoxes.end(); ++it)
        it.value()->setChecked(rights.mcpTools.contains(it.key()));
    m_noTools->setVisible(tools.isEmpty());

    const InferenceStats &stats = guest->stats();
    const QLocale number(QLocale::English);
    QString text = u"%1 requests · %2 prompt tokens · %3 generated tokens"_s
                       .arg(number.toString(stats.requests), number.toString(stats.promptTokens), number.toString(stats.completionTokens));
    if (stats.lastTotalMs >= 0) {
        text += u"\nLast request: waited %1 s, first answer after %2 s, total %3 s"_s
                    .arg(qMax<qint64>(0, stats.lastQueueMs) / 1000.0, 0, 'f', 1)
                    .arg(qMax<qint64>(0, stats.lastFirstByteMs) / 1000.0, 0, 'f', 1)
                    .arg(stats.lastTotalMs / 1000.0, 0, 'f', 1);
    }
    m_stats->setText(text);
    m_disconnect->setEnabled(guest->holdsSlot());
}
