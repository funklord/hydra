#include "page_pane.h"

#include "qtkit/qtkit_plain.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

page_pane::page_pane(bool closable, QWidget *parent) : QWidget(parent) {
	auto *column = new QVBoxLayout(this);
	column->setContentsMargins(0, 0, 0, 0);
	column->setSpacing(0);
	m_strip = new QWidget(this);
	m_strip->setObjectName("pane_strip");
	m_strip->setAutoFillBackground(true);
	auto *row = new QHBoxLayout(m_strip);
	row->setContentsMargins(8, 2, 2, 2);
	m_title = new QLabel(m_strip);
	// The page names itself: "<h1>..." is words, not a heading for Qt to draw.
	m_title->setTextFormat(Qt::PlainText);
	m_title->setObjectName("pane_title");
	m_title->setTextFormat(Qt::PlainText);   // it is the page's
	// A long title does not widen the pane.
	m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	row->addWidget(m_title, 1);
	// As high on both sides, so that the pages begin at one line.
	row->addStrut(QToolButton().sizeHint().height());
	if (closable) {
		auto *close = new QToolButton(m_strip);
		close->setObjectName("pane_close");
		close->setAutoRaise(true);
		close->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
		close->setToolTip(tr("One page again; the tab stays open"));
		close->setAccessibleName(tr("Close this side"));
		connect(close, &QToolButton::clicked, this, &page_pane::close_asked);
		row->addWidget(close);
	}
	m_strip->hide();
	column->addWidget(m_strip);
}

void page_pane::hold(QWidget *page) {
	if (m_held == page)
		return;
	let_go();
	m_held = page;
	if (page) {
		static_cast<QVBoxLayout *>(layout())->addWidget(page, 1);
		page->show();
	}
}

void page_pane::let_go() {
	if (m_held)
		layout()->removeWidget(m_held);
	m_held = nullptr;
}

void page_pane::set_strip(bool shown) { m_strip->setVisible(shown); }

void page_pane::set_title(const QString &title) {
	m_title->setText(title);
	m_title->setToolTip(qtkit_plain_tip(title));
}

void page_pane::set_active(bool on) {
	// The selection's own colours, as the row in the tree has them.
	m_strip->setBackgroundRole(on ? QPalette::Highlight : QPalette::Window);
	m_title->setForegroundRole(on ? QPalette::HighlightedText : QPalette::WindowText);
	QFont f = m_title->font();
	f.setBold(on);
	m_title->setFont(f);
}
