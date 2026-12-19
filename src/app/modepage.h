#pragma once

#include "appcontext.h"

#include <QWidget>

class FilesPage;
class McpPage;
class NavTab;
class QLabel;
class QStackedWidget;
class QVBoxLayout;

// Frame of both modes: tabs, settings and status line. The first tab belongs to the mode itself,
// MCP and files are the same everywhere.
class ModePage : public QWidget
{
    Q_OBJECT
public:
    enum Tab { Main, Mcp, Files };

    void showTab(Tab tab);

Q_SIGNALS:
    void settingsRequested();

protected:
    ModePage(AppContext *context, const QString &mainTitle, const char *mainIcon, QWidget *parent);

    QVBoxLayout *mainLayout() const { return m_main; }
    void addPages(McpPage *mcp, FilesPage *files);
    void setFooter(const QString &text);
    void refreshTabs(const TransferManager *transfers);

    AppContext *m_context;
    McpPage *m_mcpPage = nullptr;
    FilesPage *m_filesPage = nullptr;

private:
    QVBoxLayout *m_main;
    QStackedWidget *m_stack;
    NavTab *m_tabs[3];
    QLabel *m_footer;
};
