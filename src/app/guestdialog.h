#pragma once

#include <QDialog>
#include <QHash>

class AppContext;
class HostSession;
class QCheckBox;
class QLabel;
class QPushButton;
class QVBoxLayout;

// Rights and usage of one guest. Changes apply at once.
class GuestDialog : public QDialog
{
    Q_OBJECT
public:
    GuestDialog(AppContext *context, HostSession *session, const QString &guestId, QWidget *parent = nullptr);

private:
    void refresh();
    void applyRights();

    AppContext *m_context;
    HostSession *m_session;
    QString m_guest;
    QLabel *m_state;
    QCheckBox *m_model;
    QCheckBox *m_files;
    QVBoxLayout *m_tools;
    QHash<QString, QCheckBox *> m_toolBoxes;
    QLabel *m_noTools;
    QLabel *m_stats;
    QPushButton *m_disconnect;
};
