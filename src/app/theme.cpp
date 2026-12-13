#include "theme.h"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFontDatabase>
#include <QMenu>
#include <QPainter>
#include <QStyle>
#include <QStyleHints>
#include <QSvgRenderer>
#include <QTimer>
#include <QToolButton>

namespace theme {

static const char StyleSheet[] = R"(
* { font-family: "Segoe UI"; font-size: 14px; color: #f2f4f7; }
QMainWindow, QDialog, #page { background: #12161b; }
QToolTip { background: #262c34; border: 1px solid #4a525c; padding: 4px; }
#card { background: #1a1f26; border: 1px solid #323941; border-radius: 8px; }
#guest { background: transparent; border: 1px solid #323941; border-radius: 7px; }
#title { font-size: 27px; font-weight: 700; }
#heading { font-size: 18px; font-weight: 600; }
#muted { color: #9aa3ae; }
#mono { font-family: "Cascadia Mono", "Consolas"; font-size: 15px; }
#dot { font-size: 19px; }
#line { background: #323941; border: none; }
QLineEdit, QComboBox, QSpinBox {
    background: #151a20; border: 1px solid #5a626c; border-radius: 6px;
    padding: 0 12px; min-height: 34px; selection-background-color: #6f7ff2;
}
QLineEdit { font-family: "Cascadia Mono", "Consolas"; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border-color: #8b93ff; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled { color: #c3c9d1; border-color: #434a53; }
QComboBox::drop-down { border: none; width: 34px; }
QComboBox::down-arrow { image: url(:/icons/chevron.svg); width: 16px; height: 16px; }
QComboBox QAbstractItemView { background: #1a1f26; border: 1px solid #5a626c; selection-background-color: #39415c; outline: none; }
QSpinBox::up-button, QSpinBox::down-button { width: 0; border: none; }
QPushButton { border-radius: 7px; padding: 0 16px; min-height: 36px; }
QPushButton[kind="primary"] { background: #6f7ff2; border: 1px solid #6f7ff2; font-size: 15px; font-weight: 600; min-height: 42px; }
QPushButton[kind="primary"]:hover { background: #7f8df6; }
QPushButton[kind="primary"]:pressed { background: #5f6fe0; }
QPushButton[kind="secondary"] { background: #2e343c; border: 1px solid #4a525c; }
QPushButton[kind="secondary"]:hover { background: #3a414b; }
QPushButton[kind="outline"] { background: transparent; border: 1px solid #d5dae0; font-size: 15px; font-weight: 600; min-height: 42px; }
QPushButton[kind="outline"]:hover { background: #20262e; }
QPushButton:focus { border-color: #ffffff; }
QPushButton:disabled { background: #262b32; border-color: #353c45; color: #7c8590; }
QPushButton[kind="tab"] { background: transparent; border: none; border-radius: 6px; min-height: 36px; font-weight: 600; }
QPushButton[kind="tab"]:hover { background: #262c34; }
QPushButton[kind="tab"]:checked { background: #6f7ff2; }
QPushButton[kind="choice"] { background: #1a1f26; border: 1px solid #323941; border-radius: 8px; font-size: 18px; font-weight: 600; min-height: 110px; }
QPushButton[kind="choice"]:hover { border-color: #8b93ff; background: #20262e; }
#segment { background: #151a20; border: 1px solid #434a53; border-radius: 7px; }
QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 5px; }
QToolButton:hover, QToolButton:focus { background: #262c34; border-color: #434a53; }
QToolButton::menu-indicator { image: none; }
QMenu { background: #1a1f26; border: 1px solid #434a53; padding: 4px; }
QMenu::item { padding: 7px 22px; border-radius: 4px; }
QMenu::item:selected { background: #39415c; }
QMenu::item:disabled { color: #7c8590; }
QTabWidget::pane { border: none; }
QTabBar::tab { background: transparent; color: #9aa3ae; padding: 9px 14px; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #f2f4f7; border-bottom-color: #8b93ff; }
QCheckBox { spacing: 9px; }
QCheckBox:disabled { color: #7c8590; }
QCheckBox::indicator { width: 18px; height: 18px; background: #151a20; border: 1px solid #7c8590; border-radius: 4px; }
QCheckBox::indicator:hover, QCheckBox::indicator:focus { border-color: #8b93ff; }
QCheckBox::indicator:checked { background: #6f7ff2; border-color: #6f7ff2; image: url(:/icons/check.svg); }
QCheckBox::indicator:disabled { background: #262b32; border-color: #353c45; }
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
    layout->setContentsMargins(16, 13, 16, 15);
    layout->setSpacing(8);
    parent->addWidget(card);
    return layout;
}

QLabel *label(const QString &text, const char *objectName)
{
    auto *result = new QLabel(text);
    // Model and guest names come from outside and must not trigger rich text.
    result->setTextFormat(Qt::PlainText);
    if (objectName)
        result->setObjectName(QString::fromLatin1(objectName));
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

void copyWithFeedback(QPushButton *button, const QString &text)
{
    QGuiApplication::clipboard()->setText(text);
    if (button->property("restoreText").isValid())
        return; // confirmation still showing
    button->setProperty("restoreText", button->text());
    button->setText(QStringLiteral("  Copied"));
    QTimer::singleShot(1400, button, [button] {
        const QString text = button->property("restoreText").toString();
        button->setProperty("restoreText", QVariant());
        button->setText(text);
    });
}

void setButtonText(QPushButton *button, const QString &text)
{
    if (button->property("restoreText").isValid())
        button->setProperty("restoreText", text);
    else
        button->setText(text);
}

PageHeader::PageHeader(const QString &title, const QString &switchText, QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 0, 0, 4);
    layout->setSpacing(8);
    layout->addWidget(label(title, "title"));
    layout->addStretch();
    m_dot = label(QStringLiteral("●"), "dot");
    m_status = label(QString());
    layout->addWidget(m_dot);
    layout->addWidget(m_status);

    auto *menuButton = new QToolButton;
    menuButton->setIcon(icon(QStringLiteral("gear")));
    menuButton->setIconSize({20, 20});
    menuButton->setToolTip(QStringLiteral("Menu"));
    menuButton->setAccessibleName(QStringLiteral("Menu"));
    menuButton->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(menuButton);
    connect(menu->addAction(QStringLiteral("Settings…")), &QAction::triggered, this,
            &PageHeader::settingsRequested);
    m_switch = menu->addAction(switchText);
    connect(m_switch, &QAction::triggered, this, &PageHeader::switchRequested);
    menuButton->setMenu(menu);
    layout->addWidget(menuButton);
}

void PageHeader::setStatus(const QString &text, const char *color)
{
    setColor(m_dot, color);
    m_status->setText(text);
}

void PageHeader::setSwitchEnabled(bool enabled)
{
    m_switch->setEnabled(enabled);
}

} // namespace theme
