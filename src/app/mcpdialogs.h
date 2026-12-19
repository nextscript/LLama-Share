#pragma once

#include "agentconfig.h"
#include "mcpmanager.h"

#include <QDialog>

class AppContext;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QVBoxLayout;

// Adds or edits one MCP server.
class McpServerDialog : public QDialog
{
    Q_OBJECT
public:
    McpServerDialog(const McpServerConfig &config, const QStringList &takenIds, QWidget *parent = nullptr);
    McpServerConfig config() const;

protected:
    void accept() override;

private:
    void showTransport();
    void test();
    QString problem() const;
    void setStatus(const QString &text, const char *color);

    McpServerConfig m_initial;
    QStringList m_taken;
    QLineEdit *m_id, *m_command, *m_cwd, *m_url;
    QComboBox *m_transport;
    QPlainTextEdit *m_args, *m_env, *m_headers;
    QSpinBox *m_timeout;
    QWidget *m_stdio, *m_http;
    QPushButton *m_test;
    QLabel *m_status;
    McpClient *m_probe = nullptr;
};

// Tools of a server: details, approval for other devices and a test call.
class McpToolsDialog : public QDialog
{
    Q_OBJECT
public:
    // bridge == nullptr: a local server, otherwise the tools another device offers.
    McpToolsDialog(McpManager *manager, const QString &server, McpPeerBridge *bridge, QWidget *parent = nullptr);

private:
    void refresh();
    void showTool();
    void call();
    const McpTool *current() const;

    McpManager *m_manager;
    QString m_server;
    QPointer<McpPeerBridge> m_bridge;
    bool m_remote;
    QTreeWidget *m_tree;
    QLabel *m_summary, *m_last;
    QPlainTextEdit *m_details, *m_arguments;
    QPushButton *m_call;
    bool m_calling = false;
};

// Preview of servers from the configuration of another program. Nothing is started.
class McpImportDialog : public QDialog
{
    Q_OBJECT
public:
    explicit McpImportDialog(const QStringList &existing, QWidget *parent = nullptr);
    QList<McpServerConfig> result() const { return m_new; } // disabled, without conflicts

private:
    void preview();

    QStringList m_existing;
    QList<McpServerConfig> m_new;
    QPlainTextEdit *m_json;
    QLabel *m_preview;
    QPushButton *m_import;
};

// Connects Pi or Oh My Pi to the local endpoint.
class McpAgentDialog : public QDialog
{
    Q_OBJECT
public:
    explicit McpAgentDialog(AppContext *context, QWidget *parent = nullptr);

private:
    void refresh();
    void write();

    AppContext *m_context;
    QComboBox *m_agent;
    QLabel *m_path, *m_status;
    QPlainTextEdit *m_preview;
    QPushButton *m_write;
    QByteArray m_merged;
};

// A device wants to use a tool whose owner decides about every call. Closes itself when the request is gone.
class McpConfirmDialog : public QDialog
{
    Q_OBJECT
public:
    McpConfirmDialog(McpManager *manager, const McpManager::Confirmation &request, QWidget *parent = nullptr);

protected:
    void done(int result) override;

private:
    McpManager *m_manager;
    quint64 m_id;
    bool m_closed = false;
};
