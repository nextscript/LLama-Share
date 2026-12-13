#include "hostpage.h"

#include "signalingserver.h"
#include "theme.h"

#include <QComboBox>
#include <QLineEdit>
#include <QStyle>

using theme::label;

HostPage::HostPage(AppSettings *settings, QWidget *parent) : QWidget(parent), m_settings(settings)
{
    setObjectName(QStringLiteral("page"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 14, 18, 18);
    layout->setSpacing(13);

    m_header = new theme::PageHeader(QStringLiteral("Share model"), QStringLiteral("Switch to client"));
    connect(m_header, &theme::PageHeader::settingsRequested, this, &HostPage::settingsRequested);
    connect(m_header, &theme::PageHeader::switchRequested, this, &HostPage::switchRequested);
    layout->addWidget(m_header);

    QVBoxLayout *serverCard = theme::addCard(layout);
    serverCard->addWidget(label(QStringLiteral("llama.cpp server")));
    auto *serverRow = new QHBoxLayout;
    serverRow->setSpacing(10);
    m_server = new QLineEdit(settings->serverUrl);
    m_server->setObjectName(QStringLiteral("server"));
    m_server->setAccessibleName(QStringLiteral("Address of the llama.cpp server"));
    m_test = theme::button(QStringLiteral("Test"), "secondary");
    m_test->setObjectName(QStringLiteral("test"));
    serverRow->addWidget(m_server, 1);
    serverRow->addWidget(m_test);
    serverCard->addLayout(serverRow);
    serverCard->addSpacing(3);
    serverCard->addWidget(label(QStringLiteral("Model")));
    m_model = new QComboBox;
    m_model->setObjectName(QStringLiteral("model"));
    m_model->setAccessibleName(QStringLiteral("Model"));
    m_model->setPlaceholderText(QStringLiteral("Test the connection first"));
    serverCard->addWidget(m_model);

    QVBoxLayout *inviteCard = theme::addCard(layout);
    inviteCard->addWidget(theme::heading(QStringLiteral("Invitation")));
    m_internet = theme::button(QStringLiteral("  Start internet sharing"), "secondary", "globe");
    m_internet->setObjectName(QStringLiteral("internet"));
    inviteCard->addWidget(m_internet);
    m_internetHint = label(QString(), "muted");
    m_internetHint->setWordWrap(true);
    inviteCard->addWidget(m_internetHint);
    m_invite = theme::button(QStringLiteral("Copy invitation link"), "primary", "link");
    m_invite->setObjectName(QStringLiteral("invite"));
    inviteCard->addWidget(m_invite);
    m_inviteHint = label(QString(), "muted");
    m_inviteHint->setWordWrap(true);
    inviteCard->addWidget(m_inviteHint);

    QVBoxLayout *guestCard = theme::addCard(layout);
    guestCard->addWidget(theme::heading(QStringLiteral("Connected clients")));
    auto *guest = new QFrame;
    guest->setObjectName(QStringLiteral("guest"));
    guest->setMinimumHeight(52);
    auto *guestOuter = new QHBoxLayout(guest);
    guestOuter->setContentsMargins(14, 5, 8, 5);
    m_noGuest = label(QString(), "muted");
    guestOuter->addWidget(m_noGuest);
    m_guestRow = new QWidget;
    auto *guestLayout = new QHBoxLayout(m_guestRow);
    guestLayout->setContentsMargins(0, 0, 0, 0);
    guestLayout->setSpacing(12);
    auto *userIcon = new QLabel;
    userIcon->setPixmap(theme::icon(QStringLiteral("user")).pixmap(24, 24));
    m_guestName = label(QString());
    m_guestName->setStyleSheet(QStringLiteral("font-size: 15px; font-weight: 600"));
    m_guestPath = label(QString());
    m_disconnect = theme::button(QStringLiteral("Disconnect"), "secondary");
    m_disconnect->setObjectName(QStringLiteral("disconnect"));
    guestLayout->addWidget(userIcon);
    guestLayout->addWidget(m_guestName);
    guestLayout->addStretch(1);
    guestLayout->addWidget(m_guestPath);
    guestLayout->addStretch(1);
    guestLayout->addWidget(m_disconnect);
    guestOuter->addWidget(m_guestRow);
    guestCard->addWidget(guest);
    guestCard->addWidget(theme::line());
    auto *stats = new QHBoxLayout;
    stats->setSpacing(20);
    const auto addStat = [&](const QString &title) {
        auto *column = new QVBoxLayout;
        column->setSpacing(1);
        column->addWidget(label(title, "muted"));
        QLabel *value = label(QString(), "mono");
        column->addWidget(value);
        stats->addLayout(column, 1);
        return value;
    };
    m_active = addStat(QStringLiteral("Active requests"));
    stats->addWidget(theme::line(true));
    m_waiting = addStat(QStringLiteral("Queue"));
    guestCard->addLayout(stats);

    m_notice = label(QString());
    m_notice->setObjectName(QStringLiteral("notice"));
    m_notice->setWordWrap(true);
    theme::setColor(m_notice, theme::Red);
    m_notice->hide();
    layout->addWidget(m_notice);
    layout->addStretch();

    m_toggle = theme::button(QStringLiteral("Start sharing"), "primary", "play");
    m_toggle->setObjectName(QStringLiteral("toggle"));
    layout->addWidget(m_toggle);

    connect(m_test, &QPushButton::clicked, this, &HostPage::testServer);
    connect(m_server, &QLineEdit::returnPressed, this, &HostPage::testServer);
    connect(m_server, &QLineEdit::textEdited, this, [this] {
        // The models belong to the old address.
        m_models.clear();
        m_model->clear();
        refresh();
    });
    connect(m_invite, &QPushButton::clicked, &m_session, &HostSession::requestInvitation);
    connect(m_disconnect, &QPushButton::clicked, &m_session, &HostSession::disconnectGuest);
    connect(m_toggle, &QPushButton::clicked, this, &HostPage::toggleShare);
    connect(m_internet, &QPushButton::clicked, this, &HostPage::toggleInternet);
    connect(&m_tunnel, &Tunnel::changed, this, &HostPage::refresh);
    connect(&m_tunnel, &Tunnel::ready, this, &HostPage::useTunnel);
    connect(&m_tunnel, &Tunnel::failed, this, &HostPage::showNotice);
    connect(&m_session, &HostSession::changed, this, &HostPage::refresh);
    connect(&m_session, &HostSession::notice, this, &HostPage::showNotice);
    connect(&m_session, &HostSession::invitationReady, this,
            [this](const QString &link, const QDateTime &expires) {
                m_inviteExpires = expires;
                showNotice({});
                theme::copyWithFeedback(m_invite, link);
                refresh();
            });
    refresh();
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
        showNotice(QStringLiteral("The address must start with http:// and point to this computer, "
                                  "for example http://127.0.0.1:8080."));
        return;
    }
    m_testing = true;
    showNotice({});
    refresh();
    m_probe.configure(*url, m_settings->apiKey.toUtf8());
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
            if (error.isEmpty() && m_settings->serverUrl != tested) {
                m_settings->serverUrl = tested;
                m_settings->save();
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

void HostPage::toggleInternet()
{
    showNotice({});
    if (m_tunnel.state() == Tunnel::State::Off) {
        m_tunnel.start();
        return;
    }
    // Without the tunnel the address of this share is no longer reachable.
    if (m_tunnel.state() == Tunnel::State::Ready && m_session.config().signalingUrl == m_tunnel.url())
        m_session.stop();
    m_tunnel.stop();
}

void HostPage::useTunnel()
{
    if (m_session.hasGuest() || m_session.guestConnecting()) {
        showNotice(QStringLiteral("The tunnel is up. It takes effect the next time you start sharing, so that the connected guest can stay."));
        return;
    }
    m_session.stop(); // restart a home network share with the public address
    startShare();
}

void HostPage::startShare()
{
    const int index = m_model->currentIndex();
    const auto url = LlamaServer::normalizeUrl(m_server->text());
    if (m_preparing || index < 0 || index >= m_models.size() || !url)
        return;
    HostConfig config;
    QString error;
    config.ice = m_settings->iceConfig(&error);
    config.signalingUrl = m_tunnel.state() == Tunnel::State::Ready
                              ? m_tunnel.url()
                              : QUrl(m_settings->activeSignalingUrl(), QUrl::StrictMode);
    if (!isAllowedSignalingUrl(config.signalingUrl))
        error = QStringLiteral("The settings lack a valid signaling address (wss:// or an IP address on the home network).");
    if (!error.isEmpty()) {
        showNotice(error);
        return;
    }
    const LlamaModel model = m_models[index];
    config.serverUrl = *url;
    config.apiKey = m_settings->apiKey.toUtf8();
    if (m_settings->apiKeyForGuests)
        config.guestKey = config.apiKey;
    config.model = model.id;
    config.signalingSecret = m_settings->hostSecret;
    config.limits.maxOutputTokens = m_settings->maxOutputTokens;
    config.limits.maxQueued = m_settings->maxQueued;
    config.inviteTtlSeconds = m_settings->inviteMinutes * 60;

    ensureLocalSignaling(config.signalingUrl);
    m_preparing = true;
    m_inviteExpires = {};
    showNotice({});
    refresh();
    m_probe.fetchContextSize(model.id, [this, config, model](int serverContext) mutable {
        m_preparing = false;
        int context = serverContext > 0 ? serverContext : model.contextTokens;
        const int limit = m_settings->contextTokens;
        if (limit > 0)
            context = context > 0 ? qMin(context, limit) : limit;
        config.limits.setContext(context);
        m_session.start(config);
    });
}

void HostPage::ensureLocalSignaling(const QUrl &url)
{
    const int port = url.port(80);
    if (m_localSignaling && m_localSignaling->port() == port && m_localSignalingHost == url.host())
        return;
    delete std::exchange(m_localSignaling, nullptr);
    if (url.scheme() != QLatin1String("ws"))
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

void HostPage::refresh()
{
    using State = HostSession::State;
    const State state = m_session.state();
    const bool active = state == State::Active;
    const bool busy = isBusy();

    if (active && !m_session.serverReachable())
        m_header->setStatus(QStringLiteral("Server unreachable"), theme::Red);
    else if (active)
        m_header->setStatus(QStringLiteral("Sharing active"), theme::Green);
    else if (busy)
        m_header->setStatus(QStringLiteral("Starting …"), theme::Amber);
    else if (state == State::Ended)
        m_header->setStatus(QStringLiteral("Sharing stopped"), theme::Muted);
    else
        m_header->setStatus(QStringLiteral("Not shared"), theme::Muted);
    m_header->setSwitchEnabled(!busy);

    m_server->setEnabled(!busy);
    m_model->setEnabled(!busy && !m_models.isEmpty());
    m_test->setVisible(!busy);
    m_test->setEnabled(!m_testing);
    m_test->setText(m_testing ? QStringLiteral("Testing …") : QStringLiteral("Test"));

    const bool guest = m_session.hasGuest();
    const bool connecting = m_session.guestConnecting();
    const Tunnel::State tunnel = m_tunnel.state();
    theme::setButtonText(m_internet, tunnel == Tunnel::State::Off        ? QStringLiteral("  Start internet sharing")
                                     : tunnel == Tunnel::State::Starting ? QStringLiteral("  Cancel")
                                                                         : QStringLiteral("  Stop internet sharing"));
    m_internet->setEnabled(tunnel == Tunnel::State::Starting
                           || (!m_preparing && state != State::Starting
                               && (tunnel == Tunnel::State::Ready
                                   || (!guest && !connecting && !m_testing && m_model->currentIndex() >= 0))));
    m_internetHint->setText(tunnel == Tunnel::State::Off ? QStringLiteral("For guests outside your home network, via Cloudflare without an account.")
                            : tunnel == Tunnel::State::Starting ? m_tunnel.status()
                                                                : QStringLiteral("Tunnel active. Invitations work over the internet as long as the app is running."));
    m_invite->setEnabled(active && m_session.signalingOnline() && !guest && !connecting);
    QString hint;
    if (!active)
        hint = QStringLiteral("Available once sharing is running.");
    else if (guest || connecting)
        hint = QStringLiteral("Invitation used. A new link is possible once the guest is disconnected.");
    else if (!m_session.signalingOnline())
        hint = QStringLiteral("Signaling service disconnected. Reconnecting …");
    else if (isLoopbackHost(m_session.config().signalingUrl.host()))
        hint = QStringLiteral("The signaling service only runs locally. Guests on other computers cannot reach it.");
    else if (m_session.config().signalingUrl.scheme() == QLatin1String("ws"))
        hint = QStringLiteral("Single use, valid for %1 minutes. Only for guests on your home network.")
                   .arg(m_settings->inviteMinutes);
    else if (m_inviteExpires > QDateTime::currentDateTimeUtc())
        hint = QStringLiteral("Single use, valid until %1.")
                   .arg(m_inviteExpires.toLocalTime().toString(QStringLiteral("HH:mm")));
    else
        hint = QStringLiteral("Single use, valid for %1 minutes.").arg(m_settings->inviteMinutes);
    m_inviteHint->setText(hint);

    m_guestRow->setVisible(guest);
    m_noGuest->setVisible(!guest);
    m_noGuest->setText(connecting ? QStringLiteral("Guest is connecting …") : QStringLiteral("No guest connected"));
    if (guest) {
        m_guestName->setText(m_session.guestName());
        const bool relay = m_session.path() == PeerLink::Path::Relay;
        const bool known = m_session.path() != PeerLink::Path::Unknown;
        m_guestPath->setText(relay   ? QStringLiteral("●  Via TURN")
                             : known ? QStringLiteral("●  Direct · WebRTC")
                                     : QStringLiteral("●  Connected"));
        theme::setColor(m_guestPath, relay ? theme::Amber : theme::Green);
    }
    m_active->setText(QStringLiteral("%1 / %2").arg(m_session.activeRequests()).arg(ShareLimits().maxActive));
    m_waiting->setText(QString::number(m_session.waitingRequests()));

    const bool running = state == State::Starting || active;
    const QString kind = running ? QStringLiteral("outline") : QStringLiteral("primary");
    m_toggle->setEnabled(running || (!m_preparing && !m_testing && tunnel != Tunnel::State::Starting && m_model->currentIndex() >= 0));
    if (m_toggle->property("kind").toString() != kind) {
        m_toggle->setProperty("kind", kind);
        m_toggle->setText(running ? QStringLiteral("  Stop sharing") : QStringLiteral("  Start sharing"));
        m_toggle->setIcon(theme::icon(running ? QStringLiteral("power") : QStringLiteral("play")));
        m_toggle->style()->unpolish(m_toggle); // the stylesheet depends on the kind property
        m_toggle->style()->polish(m_toggle);
    }
}
