#include "modepage.h"

#include "filespage.h"
#include "mcppage.h"
#include "theme.h"

#include <QButtonGroup>
#include <QScrollArea>
#include <QStackedWidget>

using namespace Qt::StringLiterals;

// Icon, text and a count. A QPushButton cannot show the count in its own frame by itself.
class NavTab : public QPushButton
{
public:
    NavTab(const QString &title, const char *iconName) : m_count(theme::label(QString(), "count"))
    {
        setProperty("kind", u"nav"_s);
        setCheckable(true);
        setAutoDefault(false);
        setAccessibleName(title);
        setCursor(Qt::PointingHandCursor);
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(12, 0, 12, 3);
        row->setSpacing(8);
        row->addWidget(theme::iconLabel(iconName, 20));
        row->addWidget(theme::label(title));
        row->addWidget(m_count, 0, Qt::AlignVCenter);
        m_count->hide();
        const auto children = findChildren<QLabel *>();
        for (QLabel *child : children)
            child->setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void setCount(int count, bool attention)
    {
        m_count->setText(QString::number(count));
        m_count->setVisible(count > 0);
        m_count->setStyleSheet(attention ? u"background: #14504b; border-color: #38b5a2"_s : QString());
        updateGeometry();
    }

    QSize sizeHint() const override { return {layout()->sizeHint().width(), 44}; }
    QSize minimumSizeHint() const override { return sizeHint(); }

private:
    QLabel *m_count;
};

static QScrollArea *scrolling(QWidget *content)
{
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setFocusPolicy(Qt::NoFocus);
    content->setObjectName(u"plain"_s);
    area->viewport()->setObjectName(u"plain"_s);
    area->setWidget(content);
    return area;
}

ModePage::ModePage(AppContext *context, const QString &mainTitle, const char *mainIcon, QWidget *parent)
    : QWidget(parent), m_context(context)
{
    setObjectName(u"page"_s);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *navigation = new QHBoxLayout;
    navigation->setContentsMargins(14, 0, 14, 0);
    navigation->setSpacing(4);
    m_tabs[Main] = new NavTab(mainTitle, mainIcon);
    m_tabs[Mcp] = new NavTab(u"MCP"_s, "layers");
    m_tabs[Files] = new NavTab(u"Files"_s, "file");
    m_tabs[Mcp]->setObjectName(u"navMcp"_s);
    m_tabs[Files]->setObjectName(u"navFiles"_s);
    auto *group = new QButtonGroup(this);
    for (int i = 0; i < 3; ++i) {
        group->addButton(m_tabs[i], i);
        navigation->addWidget(m_tabs[i]);
    }
    navigation->addStretch();
    QPushButton *settings = theme::iconButton("gear", u"Settings"_s);
    settings->setObjectName(u"settings"_s);
    connect(settings, &QPushButton::clicked, this, &ModePage::settingsRequested);
    navigation->addWidget(settings);
    outer->addLayout(navigation);
    auto *line = new QHBoxLayout;
    line->setContentsMargins(14, 0, 14, 0);
    line->addWidget(theme::line());
    outer->addLayout(line);

    m_stack = new QStackedWidget;
    auto *main = new QWidget;
    m_main = new QVBoxLayout(main);
    m_main->setContentsMargins(14, 12, 14, 12);
    m_main->setSpacing(10);
    m_stack->addWidget(scrolling(main));
    outer->addWidget(m_stack, 1);
    connect(group, &QButtonGroup::idClicked, m_stack, &QStackedWidget::setCurrentIndex);
    m_tabs[Main]->setChecked(true);

    auto *footer = new QFrame;
    footer->setObjectName(u"footer"_s);
    auto *footerRow = new QHBoxLayout(footer);
    footerRow->setContentsMargins(16, 7, 16, 8);
    footerRow->setSpacing(8);
    footerRow->addWidget(theme::iconLabel("chip", 20));
    m_footer = theme::label(QString());
    m_footer->setObjectName(u"footerText"_s);
    footerRow->addWidget(m_footer, 1);
    outer->addWidget(footer);
}

void ModePage::addPages(McpPage *mcp, FilesPage *files)
{
    m_mcpPage = mcp;
    m_filesPage = files;
    m_stack->addWidget(scrolling(mcp));
    m_stack->addWidget(scrolling(files));
}

void ModePage::showTab(Tab tab)
{
    m_tabs[tab]->setChecked(true);
    m_stack->setCurrentIndex(tab);
}

void ModePage::setFooter(const QString &text)
{
    m_footer->setText(text);
}

void ModePage::refreshTabs(const TransferManager *transfers)
{
    m_tabs[Mcp]->setCount(m_context->mcp.readyServers(), false);
    const int offers = transfers->openOffers();
    m_tabs[Files]->setCount(offers + transfers->activeCount(), offers > 0);
}
