#include "filespage.h"

#include "theme.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLocale>
#include <QMimeData>
#include <QProgressBar>
#include <QUrl>

using namespace Qt::StringLiterals;
using State = TransferManager::State;
using theme::label;

static QString bytes(qint64 value)
{
    return QLocale(QLocale::English).formattedDataSize(value, 1);
}

class TransferRow : public QFrame
{
public:
    TransferRow(TransferManager *transfers, quint64 key) : m_transfers(transfers), m_key(key)
    {
        setObjectName(u"row"_s);
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(10, 8, 8, 8);
        row->setSpacing(8);
        const bool outgoing = transfers->transfer(key).outgoing;
        row->addWidget(theme::iconLabel(outgoing ? "upload" : "download", 18, theme::Accent));
        auto *text = new QVBoxLayout;
        text->setSpacing(3);
        m_name = new theme::ElideLabel;
        m_name->setObjectName(u"name"_s);
        m_detail = new theme::ElideLabel;
        m_detail->setObjectName(u"small"_s);
        m_progress = new QProgressBar;
        m_progress->setRange(0, 1000);
        m_progress->setTextVisible(false);
        text->addWidget(m_name);
        text->addWidget(m_detail);
        text->addWidget(m_progress);
        row->addLayout(text, 1);

        m_accept = add(row, "check", u"Accept"_s, theme::Green, [this] { m_transfers->accept(m_key); });
        m_accept->setObjectName(u"accept"_s);
        m_acceptTo = add(row, "folder", u"Accept into another folder…"_s, theme::Text, [this] {
            const QString folder = QFileDialog::getExistingDirectory(window(), u"Save received file in"_s, m_transfers->folder());
            if (!folder.isEmpty())
                m_transfers->accept(m_key, folder);
        });
        m_reject = add(row, "close", u"Decline"_s, theme::Red, [this] { m_transfers->reject(m_key); });
        m_pause = add(row, "pause", u"Pause"_s, theme::Text, [this] {
            if (m_transfers->transfer(m_key).pausedHere)
                m_transfers->resume(m_key);
            else
                m_transfers->pause(m_key);
        });
        m_retry = add(row, "refresh", u"Offer again"_s, theme::Text, [this] {
            // The same device if it is still there, otherwise the only one connected.
            const auto peers = m_transfers->peers();
            const QString previous = m_transfers->transfer(m_key).peerId;
            const bool present = std::any_of(peers.begin(), peers.end(), [&](const auto &p) { return p.id == previous; });
            m_transfers->retry(m_key, present || peers.size() != 1 ? previous : peers.first().id);
        });
        m_open = add(row, "folder", u"Show in folder"_s, theme::Text, [this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_transfers->transfer(m_key).path).path()));
        });
        m_cancel = add(row, "close", u"Cancel"_s, theme::Red, [this] { m_transfers->cancel(m_key); });
    }

    void refresh(const TransferManager::Transfer &t, bool connected)
    {
        m_name->setFullText(t.name);
        const bool offer = t.state == State::Offered;
        const bool incomingOffer = offer && !t.outgoing;
        QString status;
        switch (t.state) {
        case State::Offered:
            status = t.outgoing && !connected ? u"waiting for the connection"_s
                     : t.outgoing             ? u"waiting for consent"_s
                     : t.continuation         ? u"continue from %1?"_s.arg(bytes(t.confirmed))
                                              : u"accept?"_s;
            break;
        case State::Waiting: status = u"waiting for other transfers"_s; break;
        case State::Preparing: status = u"checking …"_s; break;
        case State::Active:
            status = t.pausedHere ? u"paused"_s : t.pausedThere ? u"paused by the other side"_s : bytes(t.bytesPerSecond) + u"/s"_s;
            if (!t.paused() && t.bytesPerSecond > 0) {
                const qint64 left = (t.size - t.confirmed) / t.bytesPerSecond;
                status += left >= 60 ? u" · %1 min left"_s.arg((left + 59) / 60) : u" · %1 s left"_s.arg(left + 1);
            }
            break;
        case State::Verifying: status = u"verifying SHA-256 …"_s; break;
        case State::Completed: status = u"complete, SHA-256 verified"_s; break;
        case State::Rejected: status = t.outgoing && !t.error.isEmpty() ? t.error : u"declined"_s; break;
        case State::Cancelled: status = t.error.isEmpty() ? u"cancelled"_s : t.error; break;
        case State::Interrupted: status = u"interrupted, can be continued after reconnecting"_s; break;
        case State::Failed: status = t.error; break;
        }
        const bool partial = t.state == State::Active || t.state == State::Interrupted;
        m_detail->setFullText((t.outgoing ? u"to %1 · %2 · %3"_s : u"from %1 · %2 · %3"_s)
                                  .arg(t.peerName, partial ? u"%1 of %2"_s.arg(bytes(t.confirmed), bytes(t.size)) : bytes(t.size), status));
        theme::setColor(m_detail, t.state == State::Completed ? theme::Green
                                  : t.state == State::Failed  ? theme::Red
                                  : incomingOffer || t.state == State::Interrupted ? theme::Amber
                                                                                   : theme::Muted);
        m_progress->setVisible(t.running() || t.state == State::Interrupted);
        m_progress->setValue(t.size > 0 ? int(double(t.confirmed) / double(t.size) * 1000) : 1000);

        m_accept->setVisible(incomingOffer);
        m_acceptTo->setVisible(incomingOffer && !t.continuation);
        m_reject->setVisible(incomingOffer);
        m_pause->setVisible(t.state == State::Active);
        theme::setButtonIcon(m_pause, t.pausedHere ? "play" : "pause");
        m_pause->setToolTip(t.pausedHere ? u"Continue"_s : u"Pause"_s);
        m_retry->setVisible(t.outgoing && t.finished() && t.state != State::Completed && !m_transfers->peers().isEmpty());
        m_open->setVisible(!t.outgoing && t.state == State::Completed);
        m_cancel->setVisible(!t.finished() && !incomingOffer);
    }

private:
    template <typename Action>
    QPushButton *add(QHBoxLayout *row, const char *iconName, const QString &toolTip, const char *color, Action action)
    {
        QPushButton *button = theme::iconButton(iconName, toolTip, color);
        connect(button, &QPushButton::clicked, this, action);
        row->addWidget(button);
        return button;
    }

    TransferManager *m_transfers;
    quint64 m_key;
    theme::ElideLabel *m_name, *m_detail;
    QProgressBar *m_progress;
    QPushButton *m_accept, *m_acceptTo, *m_reject, *m_pause, *m_retry, *m_open, *m_cancel;
};

FilesPage::FilesPage(AppContext *context, TransferManager *transfers, QWidget *parent)
    : QWidget(parent), m_context(context), m_transfers(transfers)
{
    setAcceptDrops(true);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(10);

    QVBoxLayout *sendCard = theme::addCard(layout);
    theme::cardHeader(sendCard, "upload", u"Send files"_s)->addStretch();
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    m_peer = new QComboBox;
    m_peer->setObjectName(u"filePeer"_s);
    m_peer->setAccessibleName(u"Recipient"_s);
    m_peer->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); // long names must not widen the window
    m_peer->setMinimumContentsLength(8);
    m_send = theme::button(u"Choose files…"_s, "primary", "file");
    m_send->setObjectName(u"sendFiles"_s);
    row->addWidget(m_peer, 1);
    row->addWidget(m_send);
    sendCard->addLayout(row);
    m_hint = label(QString(), "muted");
    m_hint->setWordWrap(true);
    sendCard->addWidget(m_hint);

    QVBoxLayout *listCard = theme::addCard(layout);
    QHBoxLayout *header = theme::cardHeader(listCard, "file", u"Transfers"_s);
    header->addStretch();
    m_clear = theme::button(u"Clear finished"_s, "secondary");
    header->addWidget(m_clear);
    auto *frame = new QFrame;
    frame->setObjectName(u"list"_s);
    auto *frameLayout = new QVBoxLayout(frame);
    frameLayout->setContentsMargins(1, 1, 1, 1);
    frameLayout->setSpacing(0);
    m_list = new QVBoxLayout;
    m_list->setSpacing(0);
    frameLayout->addLayout(m_list);
    m_empty = label(u"No transfers yet"_s, "muted");
    m_empty->setContentsMargins(12, 12, 12, 12);
    frameLayout->addWidget(m_empty);
    listCard->addWidget(frame);
    auto *folderRow = new QHBoxLayout;
    folderRow->setSpacing(8);
    folderRow->addWidget(label(u"Received files:"_s, "muted"));
    m_folder = new theme::ElideLabel;
    folderRow->addWidget(m_folder, 1);
    QPushButton *change = theme::button(u"Change…"_s, "secondary");
    folderRow->addWidget(change);
    listCard->addLayout(folderRow);

    m_notice = label(QString());
    m_notice->setWordWrap(true);
    theme::setColor(m_notice, theme::Red);
    m_notice->hide();
    layout->addWidget(m_notice);
    layout->addStretch();

    connect(m_send, &QPushButton::clicked, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(window(), u"Send to %1"_s.arg(m_peer->currentText()));
        if (!paths.isEmpty())
            send(paths);
    });
    connect(m_clear, &QPushButton::clicked, m_transfers, &TransferManager::clearFinished);
    connect(change, &QPushButton::clicked, this, &FilesPage::chooseFolder);
    connect(m_peer, &QComboBox::activated, this, [this] { m_chosen = targetPeer(); });
    connect(m_peer, &QComboBox::currentIndexChanged, this, &FilesPage::refresh);
    connect(m_transfers, &TransferManager::changed, this, &FilesPage::refresh);
    connect(m_transfers, &TransferManager::peersChanged, this, &FilesPage::refreshPeers);
    connect(m_context, &AppContext::changed, this, &FilesPage::refresh);
    refreshPeers();
}

QString FilesPage::targetPeer() const
{
    return m_peer->currentData().toString();
}

void FilesPage::selectPeer(const QString &peerId)
{
    m_chosen = peerId;
    if (const int index = m_peer->findData(peerId); index >= 0)
        m_peer->setCurrentIndex(index);
}

void FilesPage::setRelay(bool relay)
{
    if (std::exchange(m_relay, relay) != relay)
        refresh();
}

void FilesPage::send(const QStringList &paths)
{
    const QString problem = m_transfers->sendFiles(targetPeer(), paths);
    m_notice->setText(problem);
    m_notice->setVisible(!problem.isEmpty());
}

void FilesPage::chooseFolder()
{
    const QString folder = QFileDialog::getExistingDirectory(window(), u"Folder for received files"_s, m_transfers->folder());
    if (folder.isEmpty())
        return;
    AppSettings settings = m_context->settings;
    settings.downloadFolder = folder;
    m_context->update(settings);
}

void FilesPage::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls() && !targetPeer().isEmpty())
        event->acceptProposedAction();
}

void FilesPage::dropEvent(QDropEvent *event)
{
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    }
    if (!paths.isEmpty())
        send(paths);
    event->acceptProposedAction();
}

void FilesPage::refreshPeers()
{
    const auto peers = m_transfers->peers();
    {
        const QSignalBlocker blocker(m_peer);
        m_peer->clear();
        for (const auto &peer : peers) {
            const auto same = std::count_if(peers.begin(), peers.end(), [&](const auto &p) { return p.name == peer.name; });
            m_peer->addItem(same > 1 ? u"%1 (%2)"_s.arg(peer.name, peer.id.left(4)) : peer.name, peer.id);
        }
        // With several recipients, one preselected by the app could be the wrong one.
        m_peer->setPlaceholderText(peers.isEmpty() ? u"Nobody connected"_s : u"Choose a recipient"_s);
        m_peer->setCurrentIndex(peers.size() == 1 ? 0 : m_peer->findData(m_chosen));
    }
    refresh();
}

void FilesPage::refresh()
{
    const bool target = !targetPeer().isEmpty();
    m_peer->setEnabled(m_peer->count() > 0);
    m_send->setEnabled(target);
    m_hint->setText(!m_context->settings.filesEnabled ? u"File transfers are switched off in the settings."_s
                    : m_peer->count() == 0 ? u"Available once a device with version 1.0 or newer is connected."_s
                    : !target              ? u"Choose who should receive the files."_s
                    : m_relay ? u"Drop files here or choose them. Part of the traffic runs through the TURN relay, which can cost extra."_s
                              : u"Drop files here or choose them. The other side has to accept every file."_s);
    m_folder->setFullText(QDir::toNativeSeparators(m_context->settings.downloadFolder));

    auto transfers = m_transfers->transfers();
    std::reverse(transfers.begin(), transfers.end()); // newest first
    // Offers come first: they are waiting for an answer.
    std::stable_partition(transfers.begin(), transfers.end(),
                          [](const auto &t) { return !t.outgoing && t.state == State::Offered; });
    QList<quint64> keys;
    for (const auto &transfer : std::as_const(transfers))
        keys.append(transfer.key);
    theme::syncRows(m_list, m_rows, keys, [this](quint64 key) { return new TransferRow(m_transfers, key); });
    const auto peers = m_transfers->peers();
    for (const auto &transfer : std::as_const(transfers)) {
        const bool connected = std::any_of(peers.begin(), peers.end(), [&](const auto &p) { return p.id == transfer.peerId; });
        m_rows[transfer.key]->refresh(transfer, connected);
    }
    m_empty->setVisible(transfers.isEmpty());
    m_clear->setEnabled(std::any_of(transfers.begin(), transfers.end(), [](const auto &t) { return t.finished(); }));
}
