#include "theme.h"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFontDatabase>
#include <QMimeData>
#include <QPainter>
#include <QStyle>
#include <QStyleHints>
#include <QSvgRenderer>
#include <QTimer>

namespace theme {

static const char StyleSheet[] = R"(
* { font-family: "Segoe UI"; font-size: 14px; color: #f2f4f7; }
QMainWindow, QDialog, #page { background: #0f151b; }
QScrollArea, #plain { background: transparent; border: none; }
QToolTip { background: #232c35; border: 1px solid #4a555f; padding: 4px; }
#card { background: #18212a; border: 1px solid #36414b; border-radius: 8px; }
#list { background: #111920; border: 1px solid #26303a; border-radius: 7px; }
#row { background: transparent; border: none; border-bottom: 1px solid #26303a; }
#title { font-size: 24px; font-weight: 700; }
#heading { font-size: 16px; font-weight: 600; }
#name { font-weight: 600; }
#muted { color: #98a4af; }
#small { color: #98a4af; font-size: 12px; }
#count, #guestCount { background: #232d37; border: 1px solid #4a555f; border-radius: 6px; padding: 1px 9px; }
#mono { font-family: "Cascadia Mono", "Consolas"; }
#line { background: #36414b; border: none; }
#footer { background: #141c23; border: none; border-top: 1px solid #36414b; }
QLineEdit, QComboBox, QSpinBox {
    background: #111920; border: 1px solid #56626d; border-radius: 6px;
    padding: 0 10px; min-height: 32px; selection-background-color: #1c7d72;
}
QLineEdit { font-family: "Cascadia Mono", "Consolas"; }
QPlainTextEdit, QTreeWidget { background: #111920; border: 1px solid #56626d; border-radius: 6px; padding: 4px; selection-background-color: #1c7d72; }
QPlainTextEdit { font-family: "Cascadia Mono", "Consolas"; font-size: 13px; }
QTreeWidget::item { min-height: 30px; }
QTreeWidget::item:selected { background: #17423f; }
QHeaderView::section { background: #18212a; border: none; border-bottom: 1px solid #36414b; padding: 5px; color: #98a4af; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QPlainTextEdit:focus, QTreeWidget:focus { border-color: #4fd8c4; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled { color: #c3cbd2; border-color: #3d4852; }
QComboBox::drop-down { border: none; width: 30px; }
QComboBox::down-arrow { image: url(:/icons/chevron.svg); width: 16px; height: 16px; }
QComboBox QAbstractItemView { background: #18212a; border: 1px solid #56626d; selection-background-color: #17423f; outline: none; }
QSpinBox::up-button, QSpinBox::down-button { width: 0; border: none; }
QPushButton { border-radius: 6px; padding: 0 14px; min-height: 32px; }
QPushButton[kind="primary"] { background: #14504b; border: 1px solid #38b5a2; font-weight: 600; }
QPushButton[kind="primary"]:hover { background: #1a655e; }
QPushButton[kind="primary"]:pressed { background: #103f3b; }
QPushButton[kind="secondary"] { background: #27313a; border: 1px solid #56626d; }
QPushButton[kind="secondary"]:hover { background: #323e49; }
QPushButton[kind="danger"] { background: #27313a; border: 1px solid #ff6b5b; }
QPushButton[kind="danger"]:hover { background: #42292a; }
QPushButton[kind="icon"] { background: #222c35; border: 1px solid #4a555f; padding: 0; min-width: 34px; max-width: 34px; min-height: 30px; max-height: 30px; }
QPushButton[kind="icon"]:hover { background: #323e49; }
QPushButton[kind="icon"]::menu-indicator { image: none; width: 0; }
QPushButton:focus { border-color: #ffffff; }
QPushButton:disabled { background: #1b242d; border-color: #2f3942; color: #74808b; }
QPushButton[kind="tab"] { background: transparent; border: 1px solid transparent; border-radius: 6px; font-weight: 600; }
QPushButton[kind="tab"]:hover { background: #222c35; }
QPushButton[kind="tab"]:checked { background: #14504b; border-color: #38b5a2; }
QPushButton[kind="tab"]:focus { border-color: #ffffff; }
QPushButton[kind="nav"] { background: transparent; border: none; border-bottom: 3px solid transparent; border-radius: 0; padding: 0; min-height: 40px; }
QPushButton[kind="nav"]:hover { background: #17202a; }
QPushButton[kind="nav"]:focus { background: #1d2833; }
QPushButton[kind="nav"]:checked { border-bottom-color: #4fd8c4; }
QPushButton[kind="nav"] QLabel { font-size: 15px; }
QPushButton[kind="link"] { background: transparent; border: none; padding: 0 4px; text-align: left; }
QPushButton[kind="link"]:hover, QPushButton[kind="link"]:focus { color: #4fd8c4; }
#segment { background: #131b22; border: 1px solid #36414b; border-radius: 7px; }
QProgressBar { background: #26303a; border: none; border-radius: 2px; max-height: 4px; min-height: 4px; }
QProgressBar::chunk { background: #4fd8c4; border-radius: 2px; }
QMenu { background: #18212a; border: 1px solid #4a555f; padding: 4px; }
QMenu::item { padding: 7px 22px; border-radius: 4px; }
QMenu::item:selected { background: #17423f; }
QMenu::item:disabled { color: #74808b; }
QTabWidget::pane { border: none; }
QTabBar::tab { background: transparent; color: #98a4af; padding: 9px 12px; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #f2f4f7; border-bottom-color: #4fd8c4; }
QTabBar::tab:focus { color: #4fd8c4; }
QCheckBox { spacing: 9px; }
QCheckBox:disabled { color: #74808b; }
QCheckBox::indicator, QTreeWidget::indicator { width: 17px; height: 17px; background: #111920; border: 1px solid #74808b; border-radius: 4px; }
QCheckBox::indicator:hover, QCheckBox::indicator:focus { border-color: #4fd8c4; }
QCheckBox::indicator:checked, QTreeWidget::indicator:checked { background: #23a391; border-color: #38b5a2; image: url(:/icons/check.svg); }
QCheckBox::indicator:disabled { background: #1b242d; border-color: #2f3942; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #3d4852; border-radius: 5px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: #56626d; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)";

void apply()
{
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark); // dark title bar
    QApplication::setStyle(QStringLiteral("Fusion"));
    qApp->setStyleSheet(QString::fromUtf8(StyleSheet));
}

QIcon icon(const QString &name, const char *color)
{
    QFile file(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QSvgRenderer renderer(file.readAll().replace("#f2f4f7", color));
    QIcon result;
    for (const int size : {16, 20, 24, 32, 40, 48, 64, 128, 256}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        renderer.render(&painter);
        painter.end();
        result.addPixmap(pixmap);
    }
    return result;
}

QVBoxLayout *addCard(QVBoxLayout *parent)
{
    auto *card = new QFrame;
    card->setObjectName(QStringLiteral("card"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(13, 10, 13, 12);
    layout->setSpacing(8);
    parent->addWidget(card);
    return layout;
}

QLabel *label(const QString &text, const char *objectName)
{
    auto *result = new QLabel(text);
    // Model and guest names come from outside and must not trigger rich text.
    result->setTextFormat(Qt::PlainText);
    if (objectName) {
        result->setObjectName(QString::fromLatin1(objectName));
        if (result->objectName() == QLatin1String("count"))
            result->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum); // a small box instead of the full row height
    }
    return result;
}

QLabel *heading(const QString &text)
{
    return label(text, "heading");
}

QPushButton *button(const QString &text, const char *kind, const char *iconName)
{
    auto *result = new QPushButton(text);
    result->setProperty("kind", QString::fromLatin1(kind));
    result->setCursor(Qt::PointingHandCursor);
    result->setAutoDefault(false);
    if (iconName) {
        // A little space between icon and text, as in the design.
        result->setText(QStringLiteral("  ") + text);
        result->setIcon(icon(QString::fromLatin1(iconName)));
        result->setIconSize({19, 19});
    }
    return result;
}

QFrame *line(bool vertical)
{
    auto *result = new QFrame;
    result->setObjectName(QStringLiteral("line"));
    if (vertical)
        result->setFixedWidth(1);
    else
        result->setFixedHeight(1);
    return result;
}

void setColor(QLabel *label, const char *color)
{
    label->setStyleSheet(QStringLiteral("color: %1").arg(QLatin1String(color)));
}

static void confirmCopy(QPushButton *button)
{
    if (button->property("restoreText").isValid())
        return; // confirmation still showing
    button->setProperty("restoreText", button->text());
    const QIcon previous = button->icon();
    if (button->text().isEmpty())
        button->setIcon(icon(QStringLiteral("check"), Green));
    else
        button->setText(QStringLiteral("  Copied"));
    QTimer::singleShot(1400, button, [button, previous] {
        const QString text = button->property("restoreText").toString();
        button->setProperty("restoreText", QVariant());
        button->setIcon(previous);
        button->setText(text);
    });
}

void copyWithFeedback(QPushButton *button, const QString &text)
{
    QGuiApplication::clipboard()->setText(text);
    confirmCopy(button);
}

void copySecretWithFeedback(QPushButton *button, const QString &text)
{
    auto *data = new QMimeData;
    data->setText(text);
#ifdef Q_OS_WIN
    // Documented clipboard formats; their mere presence or a DWORD of 0 is enough.
    const QString format = QStringLiteral("application/x-qt-windows-mime;value=\"%1\"");
    data->setData(format.arg(QStringLiteral("ExcludeClipboardContentFromMonitorProcessing")), QByteArray(4, '\0'));
    data->setData(format.arg(QStringLiteral("CanIncludeInClipboardHistory")), QByteArray(4, '\0'));
    data->setData(format.arg(QStringLiteral("CanUploadToCloudClipboard")), QByteArray(4, '\0'));
#endif
    QGuiApplication::clipboard()->setMimeData(data);
    confirmCopy(button);
}

void setButtonText(QPushButton *button, const QString &text)
{
    if (button->property("restoreText").isValid())
        button->setProperty("restoreText", text);
    else
        button->setText(text);
}

QLabel *iconLabel(const char *iconName, int size, const char *color)
{
    auto *result = new QLabel;
    result->setPixmap(icon(QString::fromLatin1(iconName), color).pixmap(size, size));
    result->setFixedWidth(size + 4);
    return result;
}

void setButtonIcon(QPushButton *button, const char *iconName, const char *color)
{
    // Rendering is not free and refresh() comes often.
    const QString key = QLatin1String(iconName) + QLatin1String(color);
    if (button->property("iconKey").toString() == key)
        return;
    button->setProperty("iconKey", key);
    button->setIcon(icon(QString::fromLatin1(iconName), color));
}

QPushButton *iconButton(const char *iconName, const QString &toolTip, const char *color)
{
    auto *result = button(QString(), "icon");
    setButtonIcon(result, iconName, color);
    result->setIconSize({18, 18});
    result->setToolTip(toolTip);
    result->setAccessibleName(toolTip);
    return result;
}

void setKind(QPushButton *button, const char *kind)
{
    if (button->property("kind").toString() == QLatin1String(kind))
        return;
    button->setProperty("kind", QString::fromLatin1(kind));
    button->style()->unpolish(button); // the stylesheet depends on the property
    button->style()->polish(button);
}

void setPlainToolTip(QWidget *widget, const QString &text)
{
    widget->setToolTip(text.isEmpty() ? QString() : QStringLiteral("<qt>") + text.toHtmlEscaped() + QStringLiteral("</qt>"));
}

QHBoxLayout *cardHeader(QVBoxLayout *card, const char *iconName, const QString &title, const char *color)
{
    auto *row = new QHBoxLayout;
    row->setSpacing(9);
    row->addWidget(iconLabel(iconName, 22, color));
    auto *text = new ElideLabel(title); // fonts of other systems may be much wider
    text->setObjectName(QStringLiteral("heading"));
    row->addWidget(text);
    card->addLayout(row);
    return row;
}

Badge::Badge(QWidget *parent) : QFrame(parent), m_icon(new QLabel), m_text(label(QString()))
{
    setObjectName(QStringLiteral("badge"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 2, 9, 2);
    layout->setSpacing(6);
    layout->addWidget(m_icon);
    layout->addWidget(m_text);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
}

void Badge::set(const QString &text, const char *color, const char *iconName)
{
    const QString key = text + QLatin1String(color) + QLatin1String(iconName);
    if (key == m_current)
        return;
    m_current = key;
    m_text->setText(text);
    const QColor tint(QString::fromLatin1(color));
    setStyleSheet(QStringLiteral("#badge { background: rgba(%1, %2, %3, 30); border: 1px solid rgba(%1, %2, %3, 150); border-radius: 5px; }"
                                 "#badge QLabel { color: %4; font-size: 13px; }")
                      .arg(tint.red()).arg(tint.green()).arg(tint.blue())
                      .arg(tint.lighter(115).name()));
    if (iconName) {
        m_icon->setText(QString());
        m_icon->setPixmap(icon(QString::fromLatin1(iconName), color).pixmap(15, 15));
    } else {
        m_icon->setPixmap(QPixmap());
        m_icon->setText(QStringLiteral("●"));
    }
}

ElideLabel::ElideLabel(const QString &text, QWidget *parent) : QLabel(parent)
{
    setTextFormat(Qt::PlainText);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFullText(text);
}

void ElideLabel::setFullText(const QString &text)
{
    if (text == m_full)
        return;
    m_full = text;
    updateGeometry();
    elide();
}

QSize ElideLabel::sizeHint() const
{
    ensurePolished();
    return {fontMetrics().horizontalAdvance(m_full) + 4, fontMetrics().height()};
}

void ElideLabel::resizeEvent(QResizeEvent *event)
{
    QLabel::resizeEvent(event);
    elide();
}

void ElideLabel::elide()
{
    const QString shown = fontMetrics().elidedText(m_full, Qt::ElideMiddle, width());
    if (shown != text())
        setText(shown);
    setPlainToolTip(this, shown == m_full ? QString() : m_full);
}

} // namespace theme
