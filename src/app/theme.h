#pragma once

#include <QFrame>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QVBoxLayout>

// Colors, stylesheet and small building blocks for both windows.
namespace theme {

inline constexpr char Text[] = "#f2f4f7";
inline constexpr char Muted[] = "#9aa3ae";
inline constexpr char Accent[] = "#4fd8c4";
inline constexpr char Green[] = "#5fe07a";
inline constexpr char Amber[] = "#f0a040";
inline constexpr char Red[] = "#ff6b5b";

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

// Invitations and tokens: keeps them out of the clipboard history and cloud clipboard of Windows.
void copySecretWithFeedback(QPushButton *button, const QString &text);

QLabel *iconLabel(const char *iconName, int size = 20, const char *color = Text);
// Square button without text. The tooltip is also its accessible name.
QPushButton *iconButton(const char *iconName, const QString &toolTip, const char *color = Text);
void setButtonIcon(QPushButton *button, const char *iconName, const char *color = Text);
void setKind(QPushButton *button, const char *kind);
// Names from outside must not trigger rich text here either.
void setPlainToolTip(QWidget *widget, const QString &text);
// Icon, title and stretch. Further widgets can be appended.
QHBoxLayout *cardHeader(QVBoxLayout *card, const char *iconName, const QString &title, const char *color = Text);

// Short text in a colored frame with a dot or an icon in front.
class Badge : public QFrame
{
public:
    explicit Badge(QWidget *parent = nullptr);
    void set(const QString &text, const char *color, const char *iconName = nullptr);
    QString text() const { return m_text->text(); }

private:
    QLabel *m_icon;
    QLabel *m_text;
    QString m_current;
};

// Single line that shortens its text instead of widening the window.
class ElideLabel : public QLabel
{
public:
    explicit ElideLabel(const QString &text = {}, QWidget *parent = nullptr);
    void setFullText(const QString &text);
    QString fullText() const { return m_full; }
    QSize minimumSizeHint() const override { return {24, QLabel::minimumSizeHint().height()}; }
    QSize sizeHint() const override;

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void elide();
    QString m_full;
};

// Brings the rows of a list in line with the keys. Existing rows stay, so that focus and open
// menus survive an update.
template <typename Key, typename Row, typename Create>
void syncRows(QBoxLayout *layout, QHash<Key, Row *> &rows, const QList<Key> &keys, Create create)
{
    for (auto it = rows.begin(); it != rows.end();) {
        if (keys.contains(it.key())) {
            ++it;
        } else {
            it.value()->hide();
            it.value()->deleteLater();
            it = rows.erase(it);
        }
    }
    for (qsizetype i = 0; i < keys.size(); ++i) {
        Row *&row = rows[keys[i]];
        if (!row)
            row = create(keys[i]);
        if (layout->indexOf(row) != int(i))
            layout->insertWidget(int(i), row);
    }
}

} // namespace theme
