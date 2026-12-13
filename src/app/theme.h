#pragma once

#include <QFrame>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QVBoxLayout>

// Colors, stylesheet and small building blocks for both windows.
namespace theme {

inline constexpr char Text[] = "#f2f4f7";
inline constexpr char Muted[] = "#9aa3ae";
inline constexpr char Accent[] = "#8b93ff";
inline constexpr char Green[] = "#4fe37f";
inline constexpr char Amber[] = "#f2b84b";
inline constexpr char Red[] = "#ff7b7b";

void apply();
QIcon icon(const QString &name, const char *color = Text);

// Card with padding. The layout belongs to the card.
QVBoxLayout *addCard(QVBoxLayout *parent);
QLabel *heading(const QString &text);
QLabel *label(const QString &text, const char *objectName = nullptr);
QPushButton *button(const QString &text, const char *kind, const char *iconName = nullptr);
QFrame *line(bool vertical = false);
void setColor(QLabel *label, const char *color);

// Copies to the clipboard and briefly confirms it on the button.
void copyWithFeedback(QPushButton *button, const QString &text);
// Changes the label without displacing a confirmation being shown.
void setButtonText(QPushButton *button, const QString &text);

// Page title, status dot with text, and menu.
class PageHeader : public QWidget
{
    Q_OBJECT
public:
    PageHeader(const QString &title, const QString &switchText, QWidget *parent = nullptr);
    void setStatus(const QString &text, const char *color);
    void setSwitchEnabled(bool enabled);
    QString statusText() const { return m_status->text(); }

Q_SIGNALS:
    void settingsRequested();
    void switchRequested();

private:
    QLabel *m_dot;
    QLabel *m_status;
    QAction *m_switch;
};

} // namespace theme
