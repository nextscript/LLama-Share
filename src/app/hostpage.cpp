#include "hostpage.h"

#include "filespage.h"
#include "guestdialog.h"
#include "mcppage.h"
#include "signalingserver.h"
#include "theme.h"

#include <QComboBox>
#include <QLineEdit>
#include <QMessageBox>

using namespace Qt::StringLiterals;
using theme::label;

class GuestRow : public QFrame
{
public:
    GuestRow(AppContext *context, HostSession *session, const QString &id) : m_session(session), m_id(id)
    {
        setObjectName(u"row"_s);
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(10, 5, 8, 5);
        row->setSpacing(8);
        row->addWidget(theme::iconLabel("user", 19));
        m_name = new theme::ElideLabel;
        m_name->setObjectName(u"name"_s);
        row->addWidget(m_name, 1);
        m_state = new theme::Badge;
        m_state->setObjectName(u"badge"_s);
        row->addWidget(m_state);
        m_path = new theme::Badge;
        row->addWidget(m_path);
        QPushButton *settings = theme::iconButton("gear", u"Rights and usage"_s);
        settings->setObjectName(u"guestSettings"_s);
        m_remove = theme::iconButton("unlink", u"Disconnect"_s, theme::Red);
        m_remove->setObjectName(u"disconnect"_s);
        row->addWidget(settings);
        row->addWidget(m_remove);
        connect(settings, &QPushButton::clicked, this, [this, context] {
            (new GuestDialog(context, m_session, m_id, window()))->open();
        });
        connect(m_remove, &QPushButton::clicked, this, [this] {
            const GuestContext *guest = m_session->guest(m_id);
            if (guest && guest->holdsSlot())
                m_session->disconnectGuest(m_id);
            else
                m_session->revokeGuest(m_id); // already gone: only the access is left
        });
    }

    void refresh(const GuestContext *guest, bool duplicate)
    {
        using State = GuestContext::State;
        const QString name = guest->name().isEmpty() ? u"Guest"_s : guest->name();
        m_name->setFullText(duplicate ? u"%1 (%2)"_s.arg(name, guest->shortId()) : name);
        const bool connected = guest->state() == State::Connected;
        switch (guest->state()) {
        case State::Connecting: m_state->set(u"Connecting …"_s, theme::Amber, "refresh"); break;
        case State::Connected: m_state->set(u"Connected"_s, theme::Green); break;
        case State::Reconnecting: m_state->set(u"Reconnecting …"_s, theme::Amber, "refresh"); break;
        case State::Disconnected: m_state->set(u"Offline"_s, theme::Muted); break;
        }
        const bool relay = guest->path() == PeerLink::Path::Relay;
        m_path->setVisible(connected && guest->path() != PeerLink::Path::Unknown);
        m_path->set(relay ? u"TURN"_s : u"Direct"_s, relay ? theme::Amber : theme::Accent, relay ? "relay" : "wifi");
        const bool present = guest->holdsSlot();
        m_remove->setToolTip(present ? u"Disconnect"_s : u"Remove access"_s);
        m_remove->setAccessibleName(m_remove->toolTip());
        theme::setButtonIcon(m_remove, present ? "unlink" : "close", theme::Red);
    }

private:
    HostSession *m_session;
    QString m_id;
    theme::ElideLabel *m_name;
    theme::Badge *m_state, *m_path;
    QPushButton *m_remove;
};

class InvitationRow : public QFrame
{
public:
    InvitationRow(HostSession *session, const QByteArray &id)
    {
        setObjectName(u"row"_s);
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(10, 5, 8, 5);
        row->setSpacing(8);
        row->addWidget(theme::iconLabel("link", 18, theme::Muted));
        m_text = new theme::ElideLabel;
        theme::setColor(m_text, theme::Muted);
        row->addWidget(m_text, 1);
        QPushButton *copy = theme::iconButton("copy", u"Copy invitation link"_s);
        QPushButton *revoke = theme::iconButton("close", u"Revoke invitation"_s, theme::Red);
        row->addWidget(copy);
        row->addWidget(revoke);
        connect(copy, &QPushButton::clicked, this, [session, id, copy] {
            const auto open = session->invitations();
            for (const auto &invitation : open) {
                if (invitation.id == id)
                    theme::copySecretWithFeedback(copy, invitation.link);
            }
        });
        connect(revoke, &QPushButton::clicked, session, [session, id] { session->revokeInvitation(id); });
    }

    void refresh(const QDateTime &expires)
    {
        m_text->setFullText(expires.isValid() ? u"Open invitation, until %1"_s.arg(expires.toLocalTime().toString(u"HH:mm"_s))
                                              : u"Creating invitation …"_s);
    }

private:
    theme::ElideLabel *m_text;
};

HostPage::HostPage(AppContext *context, QWidget *parent) : ModePage(context, u"Sharing"_s, "share", parent)
{
    m_session.setMcpManager(&context->mcp);
    context->configure(m_session.transfers());
    addPages(new McpPage(context, false), new FilesPage(context, m_session.transfers()));
    QVBoxLayout *layout = mainLayout();

    QVBoxLayout *serverCard = theme::addCard(layout);
    theme::cardHeader(serverCard, "box", u"llama.cpp server"_s)->addStretch();
    const auto iconRow = [serverCard](const char *iconName) {
        auto *row = new QHBoxLayout;
        row->setSpacing(9);
        row->addWidget(theme::iconLabel(iconName, 20));
        serverCard->addLayout(row);
        return row;
    };
    QHBoxLayout *row = iconRow("link");
    m_server = new QLineEdit(context->settings.serverUrl);
    m_server->setObjectName(u"server"_s);
    m_server->setAccessibleName(u"Address of the llama.cpp server"_s);
    m_test = theme::button(u"Test"_s, "secondary");
    m_test->setObjectName(u"test"_s);
    row->addWidget(m_server, 1);
    row->addWidget(m_test);
    row = iconRow("chip");
    m_model = new QComboBox;
    m_model->setObjectName(u"model"_s);
    m_model->setAccessibleName(u"Model"_s);
    m_model->setPlaceholderText(u"Test the connection first"_s);
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); // long names must not widen the window
    m_model->setMinimumContentsLength(8);
    row->addWidget(m_model, 1);
    row = new QHBoxLayout;
    m_status = label(QString());
    m_status->setObjectName(u"status"_s);
    m_toggle = theme::button(u"Start sharing"_s, "primary", "play");
    m_toggle->setObjectName(u"toggle"_s);
    row->addWidget(m_status, 1);
    row->addWidget(m_toggle);
    serverCard->addLayout(row);

    QVBoxLayout *internetCard = theme::addCard(layout);
    row = theme::cardHeader(internetCard, "cloud", u"Internet sharing"_s, theme::Amber);
    m_tunnelStatus = label(QString());
    m_tunnelStatus->setObjectName(u"tunnelStatus"_s);
    row->addSpacing(8);
    row->addWidget(m_tunnelStatus, 1);
    m_internet = theme::button(u"Start"_s, "secondary", "globe");
    m_internet->setObjectName(u"internet"_s);
    m_internet->setAccessibleName(u"Start internet sharing"_s);
    row->addWidget(m_internet);
    m_tunnelRow = new QWidget;
    row = new QHBoxLayout(m_tunnelRow);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    m_tunnelUrl = new QLineEdit;
    m_tunnelUrl->setObjectName(u"tunnelUrl"_s);
    m_tunnelUrl->setReadOnly(true);
    m_tunnelUrl->setAccessibleName(u"Tunnel address"_s);
    QPushButton *copy = theme::iconButton("copy", u"Copy tunnel address"_s);
    m_stopInternet = theme::iconButton("stop", u"Stop internet sharing"_s, theme::Red);
    m_stopInternet->setObjectName(u"stopInternet"_s);
    m_stopInternet->setStyleSheet(u"border-color: #ff6b5b"_s);
    row->addWidget(m_tunnelUrl, 1);
    row->addWidget(copy);
    row->addWidget(m_stopInternet);
    internetCard->addWidget(m_tunnelRow);
    m_internetHint = label(QString(), "muted");
    m_internetHint->setObjectName(u"internetHint"_s);
    theme::setColor(m_internetHint, theme::Muted);
    m_internetHint->setWordWrap(true);
    internetCard->addWidget(m_internetHint);

    QVBoxLayout *guestCard = theme::addCard(layout);
    row = theme::cardHeader(guestCard, "users", u"Guests"_s);
    m_guestCount = label(QString(), "count");
    m_guestCount->setObjectName(u"guestCount"_s);
    row->addWidget(m_guestCount, 0, Qt::AlignVCenter);
    row->addStretch();
    m_invite = theme::button(u"Invitation"_s, "primary", "plus");
    m_invite->setObjectName(u"invite"_s);
    m_invite->setToolTip(u"Creates a link for one guest and copies it"_s);
    row->addWidget(m_invite);
    auto *frame = new QFrame;
    frame->setObjectName(u"list"_s);
    auto *frameLayout = new QVBoxLayout(frame);
    frameLayout->setContentsMargins(1, 1, 1, 1);
    frameLayout->setSpacing(0);
    m_guestList = new QVBoxLayout;
    m_guestList->setSpacing(0);
    m_invitationList = new QVBoxLayout;
    m_invitationList->setSpacing(0);
    frameLayout->addLayout(m_guestList);
    frameLayout->addLayout(m_invitationList);
    m_guestHint = label(QString(), "muted");
    m_guestHint->setWordWrap(true);
    m_guestHint->setContentsMargins(12, 10, 12, 10);
    frameLayout->addWidget(m_guestHint);
    guestCard->addWidget(frame);

    m_notice = label(QString());
    m_notice->setObjectName(u"notice"_s);
    m_notice->setWordWrap(true);
    theme::setColor(m_notice, theme::Red);
    m_notice->hide();
    layout->addWidget(m_notice);
    layout->addStretch();

    QVBoxLayout *summaryCard = theme::addCard(layout);
    summaryCard->setContentsMargins(10, 4, 10, 4);
    row = new QHBoxLayout;
    m_mcpSummary = theme::button(u"MCP"_s, "link", "layers");
    m_filesSummary = theme::button(u"Files"_s, "link", "file");
    row->addWidget(m_mcpSummary, 1);
    row->addWidget(theme::line(true));
    row->addWidget(m_filesSummary, 1);
    summaryCard->addLayout(row);

    connect(m_test, &QPushButton::clicked, this, &HostPage::testServer);
    connect(m_server, &QLineEdit::returnPressed, this, &HostPage::testServer);
    connect(m_server, &QLineEdit::textEdited, this, [this] {
        // The models belong to the old address.
        m_models.clear();
        m_model->clear();
        refresh();
    });
    connect(m_toggle, &QPushButton::clicked, this, &HostPage::toggleShare);
    connect(m_internet, &QPushButton::clicked, this, [this] {
        if (m_tunnel.state() == Tunnel::State::Off)
            startTunnel();
        else
            stopTunnel(); // cancels the start
    });
    connect(m_stopInternet, &QPushButton::clicked, this, &HostPage::stopTunnel);
    connect(copy, &QPushButton::clicked, this, [this, copy] { theme::copyWithFeedback(copy, m_tunnelUrl->text()); });
    connect(m_invite, &QPushButton::clicked, this, [this] {
        showNotice({});
        m_session.requestInvitation();
    });
    connect(m_mcpSummary, &QPushButton::clicked, this, [this] { showTab(Mcp); });
    connect(m_filesSummary, &QPushButton::clicked, this, [this] { showTab(Files); });
    connect(&m_tunnel, &Tunnel::changed, this, &HostPage::refresh);
    connect(&m_tunnel, &Tunnel::ready, this, &HostPage::useTunnel);
    connect(&m_tunnel, &Tunnel::failed, this, &HostPage::showNotice);
    connect(&m_session, &HostSession::changed, this, &HostPage::refresh);
    connect(&m_session, &HostSession::notice, this, &HostPage::showNotice);
    connect(&m_session, &HostSession::invitationReady, this, [this](const QString &link) {
        theme::copySecretWithFeedback(m_invite, link);
        refresh();
    });
    connect(m_session.transfers(), &TransferManager::changed, this, &HostPage::refresh);
    connect(&context->mcp, &McpManager::changed, this, &HostPage::refresh);
    connect(context, &AppContext::changed, this, &HostPage::applySettings);
    refresh();
}

HostPage::~HostPage()
{
    // The session and the tunnel are destroyed before the widgets and would otherwise still report changes.
    m_session.disconnect(this);
    m_session.transfers()->disconnect(this);
    m_tunnel.disconnect(this);
    m_context->mcp.disconnect(this);
}

bool HostPage::isBusy() const
{
    return m_preparing || m_session.state() == HostSession::State::Starting
           || m_session.state() == HostSession::State::Active;
}

void HostPage::showNotice(const QString &text)
{
    m_notice->setText(text);
    m_notice->setVisible(!text.isEmpty());
}

void HostPage::testServer()
{
    if (isBusy() || m_testing)
        return;
    const auto url = LlamaServer::normalizeUrl(m_server->text());
    if (!url) {
        showNotice(u"The address must start with http:// and point to this computer, for example http://127.0.0.1:8080."_s);
        return;
    }
    m_testing = true;
    showNotice({});
    refresh();
    m_probe.configure(*url, m_context->settings.apiKey.toUtf8());
    const QString tested = m_server->text();
    m_probe.fetchModels([this, tested](const QList<LlamaModel> &models, const QString &error) {
        m_testing = false;
        if (tested == m_server->text()) {
            const QString previous = m_model->currentText();
            m_models = models;
            m_model->clear();
            for (const LlamaModel &model : models)
                m_model->addItem(model.id);
            m_model->setCurrentIndex(models.isEmpty() ? -1 : qMax(0, m_model->findText(previous)));
            showNotice(error);
            if (error.isEmpty() && m_context->settings.serverUrl != tested) {
                m_context->settings.serverUrl = tested;
                m_context->settings.save();
            }
        }
        refresh();
    });
}

void HostPage::toggleShare()
{
    if (m_session.state() == HostSession::State::Starting || m_session.state() == HostSession::State::Active)
        m_session.stop();
    else
        startShare();
}

void HostPage::startTunnel()
{
    showNotice({});
    m_tunnel.start();
    refresh();
}

void HostPage::stopTunnel()
{
    showNotice({});
    // Without the tunnel the address of this share is no longer reachable.
    if (m_tunnel.state() == Tunnel::State::Ready && m_session.config().signalingUrl == m_tunnel.url())
        m_session.stop();
    m_tunnel.stop();
    refresh();
}

void HostPage::useTunnel()
{
    // A running share moves to the new address. Connected guests stay and learn it over their connection.
    if (m_session.state() == HostSession::State::Active)
        m_session.moveSignaling(m_tunnel.url(), m_tunnel.localUrl());
    else
        startShare();
}

void HostPage::applyLimits(HostConfig *config) const
{
    const AppSettings &s = m_context->settings;
    config->limits.maxQueued = s.maxQueued;
    config->limits.maxQueuedTotal = s.maxQueuedTotal;
    config->limits.queueTimeoutSeconds = s.queueMinutes * 60;
    // More than the server has slots would only move the waiting to where nobody sees it.
    config->limits.maxActive = m_slots > 0 ? qMin(s.parallelRequests, m_slots) : s.parallelRequests;
    config->maxGuests = s.maxGuests;
}

void HostPage::applySettings()
{
    m_context->configure(m_session.transfers());
    if (m_session.state() == HostSession::State::Active) {
        HostConfig config;
        applyLimits(&config);
        if (config.maxGuests != m_session.config().maxGuests)
            m_session.setMaxGuests(config.maxGuests);
        m_session.setQueueLimits(config.limits.maxActive, config.limits.maxQueued, config.limits.maxQueuedTotal);
    }
    refresh();
}

void HostPage::startShare()
{
    const int index = m_model->currentIndex();
    const auto url = LlamaServer::normalizeUrl(m_server->text());
    if (m_preparing || index < 0 || index >= m_models.size() || !url)
        return;
    const AppSettings &settings = m_context->settings;
    HostConfig config;
    QString error;
    config.ice = settings.iceConfig(&error);
    config.signalingUrl = m_tunnel.state() == Tunnel::State::Ready
                              ? m_tunnel.url()
                              : QUrl(settings.activeSignalingUrl(), QUrl::StrictMode);
    if (!isAllowedSignalingUrl(config.signalingUrl))
        error = u"The settings lack a valid signaling address (wss:// or an IP address on the home network)."_s;
    if (!error.isEmpty()) {
        showNotice(error);
        return;
    }
    const LlamaModel model = m_models[index];
    config.serverUrl = *url;
    config.apiKey = settings.apiKey.toUtf8();
    if (settings.apiKeyForGuests)
        config.guestKey = config.apiKey;
    config.model = model.id;
    config.signalingSecret = settings.hostSecret;
    config.limits.maxOutputTokens = settings.maxOutputTokens;
    config.inviteTtlSeconds = settings.inviteMinutes * 60;
    config.allowReconnect = settings.allowReconnect;
    config.reserveSeconds = settings.reserveSeconds;
    config.credentialHours = settings.credentialHours;
    config.shareFiles = settings.filesEnabled;

    ensureLocalSignaling(config.signalingUrl);
    m_preparing = true;
    showNotice({});
    refresh();
    m_probe.fetchProps(model.id, [this, config, model](int serverContext, int slotCount) mutable {
        m_preparing = false;
        m_slots = slotCount;
        applyLimits(&config);
        int context = serverContext > 0 ? serverContext : model.contextTokens;
        const int limit = m_context->settings.contextTokens;
        if (limit > 0)
            context = context > 0 ? qMin(context, limit) : limit;
        config.limits.setContext(context);
        if (m_tunnel.state() == Tunnel::State::Ready) { // perhaps only just now
            config.signalingUrl = m_tunnel.url();
            config.signalingConnectUrl = m_tunnel.localUrl();
        }
        m_session.start(config);
    });
}

void HostPage::ensureLocalSignaling(const QUrl &url)
{
    const int port = url.port(80);
    if (m_localSignaling && m_localSignaling->port() == port && m_localSignalingHost == url.host())
        return;
    delete std::exchange(m_localSignaling, nullptr);
    if (url.scheme() != "ws"_L1)
        return;
    SignalingConfig config;
    config.port = quint16(port);
    const QHostAddress address(url.host());
    if (!address.isNull())
        config.address = address; // otherwise localhost: 127.0.0.1
    m_localSignalingHost = url.host();
    m_localSignaling = new SignalingServer(config, this);
    // Port in use (llamashare-signaling is already running) or another computer's address: use the service there.
    if (!m_localSignaling->listen())
        delete std::exchange(m_localSignaling, nullptr);
}

void HostPage::refreshInternet()
{
    const Tunnel::State tunnel = m_tunnel.state();
    const HostSession::State state = m_session.state();
    const bool inUse = state == HostSession::State::Active && m_session.config().signalingUrl == m_tunnel.url();
    const char *color = theme::Muted;
    QString status, hint;
    switch (tunnel) {
    case Tunnel::State::Off:
        status = u"Off"_s;
        hint = u"For guests outside your home network, via Cloudflare without an account."_s;
        break;
    case Tunnel::State::Starting:
        status = u"Starting …"_s;
        color = theme::Amber;
        hint = m_tunnel.status();
        break;
    case Tunnel::State::Ready:
        if (m_tunnel.isDisrupted() || (inUse && !m_session.signalingOnline() && !m_session.signalingProblem().isEmpty())) {
            status = u"Connection disrupted"_s;
            color = theme::Amber;
            hint = u"Connected guests stay. New ones have to wait until the tunnel answers again."_s;
        } else {
            status = u"Quick Tunnel active"_s;
            color = theme::Green;
            hint = u"Stays active without guests. The address changes when the tunnel is restarted."_s;
        }
        break;
    }
    m_tunnelStatus->setText(u"●  "_s + status);
    theme::setColor(m_tunnelStatus, color);
    m_internetHint->setText(hint);
    m_tunnelRow->setVisible(tunnel == Tunnel::State::Ready);
    if (tunnel == Tunnel::State::Ready && m_tunnelUrl->text() != m_tunnel.url().host())
        m_tunnelUrl->setText(m_tunnel.url().host());
    m_internet->setVisible(tunnel != Tunnel::State::Ready);
    theme::setButtonText(m_internet, tunnel == Tunnel::State::Off ? u"  Start"_s : u"  Cancel"_s);
    m_internet->setEnabled(tunnel == Tunnel::State::Starting
                           || (!m_preparing && !m_testing && state != HostSession::State::Starting && m_model->currentIndex() >= 0));
}

void HostPage::refreshGuests()
{
    const bool active = m_session.state() == HostSession::State::Active;
    const auto guests = m_session.guests();
    QStringList ids;
    bool relay = false;
    for (const GuestContext *guest : guests) {
        ids.append(guest->id());
        relay = relay || guest->path() == PeerLink::Path::Relay;
    }
    theme::syncRows(m_guestList, m_guestRows, ids,
                    [this](const QString &id) { return new GuestRow(m_context, &m_session, id); });
    for (const GuestContext *guest : guests) {
        const auto same = std::count_if(guests.begin(), guests.end(), [&](auto *g) { return g->name() == guest->name(); });
        m_guestRows[guest->id()]->refresh(guest, same > 1);
    }
    m_filesPage->setRelay(relay);

    const auto open = m_session.invitations();
    QList<QByteArray> invitationIds;
    for (const auto &invitation : open)
        invitationIds.append(invitation.id);
    theme::syncRows(m_invitationList, m_invitationRows, invitationIds,
                    [this](const QByteArray &id) { return new InvitationRow(&m_session, id); });
    for (const auto &invitation : open)
        m_invitationRows[invitation.id]->refresh(invitation.expires);

    const int maximum = active ? m_session.maxGuests() : m_context->settings.maxGuests;
    const int used = m_session.usedSlots();
    m_guestCount->setText(u"%1/%2"_s.arg(m_session.connectedGuests()).arg(maximum));
    const bool full = used >= maximum;
    m_invite->setEnabled(active && m_session.signalingOnline() && !full);

    const QUrl signaling = m_session.config().signalingUrl;
    QString hint;
    if (!active)
        hint = u"Invitations are available once sharing is running."_s;
    else if (!m_session.signalingOnline())
        hint = m_session.signalingProblem().isEmpty() ? u"Connecting to the signaling service …"_s
                                                      : m_session.signalingProblem() + u" Reconnecting …"_s;
    else if (!m_session.supportsManyGuests())
        hint = u"This signaling service is older and only supports one guest."_s;
    else if (full)
        hint = used > m_session.connectedGuests() ? u"All slots are taken, also by guests that are reconnecting."_s
                                                  : u"All slots are taken. The limit can be changed in the settings."_s;
    else if (isLoopbackHost(signaling.host()))
        hint = u"The signaling service only runs locally. Guests on other computers cannot reach it."_s;
    else if (signaling.scheme() == "ws"_L1 && guests.isEmpty())
        hint = u"No guests yet. Invitations only work on your home network."_s;
    else if (guests.isEmpty() && open.isEmpty())
        hint = u"No guests yet. Each invitation is valid once, for %1 minutes."_s.arg(m_context->settings.inviteMinutes);
    m_guestHint->setText(hint);
    m_guestHint->setVisible(!hint.isEmpty());
}

void HostPage::refresh()
{
    using State = HostSession::State;
    const State state = m_session.state();
    const bool active = state == State::Active;
    const bool busy = isBusy();

    const auto status = [this](const QString &text, const char *color) {
        m_status->setText(u"●  "_s + text);
        theme::setColor(m_status, color);
    };
    if (active && !m_session.serverReachable())
        status(u"Server unreachable"_s, theme::Red);
    else if (active)
        status(u"Sharing active"_s, theme::Green);
    else if (busy)
        status(u"Starting …"_s, theme::Amber);
    else if (state == State::Ended)
        status(u"Sharing stopped"_s, theme::Muted);
    else
        status(u"Not shared"_s, theme::Muted);

    m_server->setEnabled(!busy);
    m_model->setEnabled(!busy && !m_models.isEmpty());
    m_test->setEnabled(!busy && !m_testing);
    m_test->setText(m_testing ? u"Testing …"_s : u"Test"_s);

    const bool running = state == State::Starting || active;
    m_toggle->setEnabled(running || (!m_preparing && !m_testing && m_model->currentIndex() >= 0));
    m_toggle->setText(running ? u"  Stop"_s : u"  Start sharing"_s);
    m_toggle->setAccessibleName(running ? u"Stop sharing"_s : u"Start sharing"_s);
    theme::setKind(m_toggle, running ? "secondary" : "primary");
    theme::setButtonIcon(m_toggle, running ? "stop" : "play", running ? theme::Red : theme::Text);

    refreshInternet();
    refreshGuests();
    const int transfers = m_session.transfers()->activeCount() + m_session.transfers()->openOffers();
    m_mcpSummary->setText(u"  MCP   %1 active  ›"_s.arg(m_context->mcp.readyServers()));
    m_filesSummary->setText((transfers == 1 ? u"  Files   %1 transfer  ›"_s : u"  Files   %1 transfers  ›"_s).arg(transfers));
    refreshTabs(m_session.transfers());
    setFooter(u"%1 active · %2 waiting"_s.arg(m_session.activeRequests()).arg(m_session.waitingRequests()));
    Q_EMIT busyChanged();
}
