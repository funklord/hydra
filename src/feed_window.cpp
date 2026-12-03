#include "feed_window.h"

#include "feed_app.h"
#include "feed_cards.h"
#include "message_store.h"
#include "remote_images.h"

#include <QHBoxLayout>
#include <QMouseEvent>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {

const int k_source_role = Qt::UserRole + 1;
const int k_link_role   = feed_cards::link_role;

QString when_text(const QDateTime &t) {
	const QLocale here;
	if (t.date() == QDate::currentDate())
		return here.toString(t.time(), QLocale::ShortFormat);
	return here.toString(t, QLocale::ShortFormat);
}

}  // namespace

feed_window::feed_window(site_app_host *host, feed_app *app, message_store *store,
                         QWidget *parent)
  : QWidget(parent, Qt::Window), m_host(host), m_app(app), m_store(store) {
	setWindowTitle(QStringLiteral("Feed"));
	resize(900, 700);

	auto *outer = new QVBoxLayout(this);
	m_status = new QLabel(this);
	m_status->setWordWrap(true);
	outer->addWidget(m_status);

	auto *split = new QSplitter(this);
	m_sources = new QListWidget(split);
	m_sources->setAccessibleName(QStringLiteral("Sources"));

	auto *right = new QWidget(split);
	auto *rv = new QVBoxLayout(right);
	rv->setContentsMargins(0, 0, 0, 0);
	auto *head = new QHBoxLayout;
	m_title = new QLabel(right);
	QFont bold = m_title->font();
	bold.setBold(true);
	m_title->setFont(bold);
	head->addWidget(m_title, 1);
	m_more = new QPushButton(QStringLiteral("Load &More"), right);
	m_more->setToolTip(QStringLiteral("Read further back in this list"));
	m_open = new QPushButton(QStringLiteral("Open in a &Tab"), right);
	m_open->setToolTip(QStringLiteral("The chosen story on Facebook's own page: "
	                                  "photos, comments, likes"));
	head->addWidget(m_more);
	head->addWidget(m_open);
	rv->addLayout(head);
	m_stories = new QListWidget(right);
	m_stories->setAccessibleName(QStringLiteral("Stories"));
	m_stories->setWordWrap(true);
	m_stories->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_stories->setSpacing(4);
	// Each story a card, drawn whole; laid out again when the width moves.
	m_images = new remote_images(this);
	m_stories->setItemDelegate(new feed_cards::delegate(m_images, m_stories));
	m_stories->setResizeMode(QListView::Adjust);
	m_stories->setUniformItemSizes(false);
	m_stories->viewport()->installEventFilter(this);
	connect(m_images, &remote_images::ready, m_stories->viewport(),
	        QOverload<>::of(&QWidget::update));
	rv->addWidget(m_stories, 1);
	m_note = new QLabel(right);
	m_note->setEnabled(false);
	m_note->setWordWrap(true);
	rv->addWidget(m_note);
	split->addWidget(m_sources);
	split->addWidget(right);
	split->setStretchFactor(1, 1);
	split->setSizes({ 200, 700 });
	outer->addWidget(split, 1);

	// **A few screens by itself, then on request.** The first screen is a
	// handful of stories; three more scrolls, a few seconds apart so the
	// page has answered before it is asked again, make a list worth reading.
	m_auto = new QTimer(this);
	m_auto->setInterval(k_more_ms);
	connect(m_auto, &QTimer::timeout, this, [this] {
		if (m_more_left <= 0) {
			m_auto->stop();
			return;
		}
		// Not while the page is loading: a scroll then is lost, not late.
		if (m_host->current() != site_app_host::state::reading)
			return;
		--m_more_left;
		m_host->command(QStringLiteral("more"));
	});

	connect(m_sources, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
		if (item)
			choose(item->data(k_source_role).toString());
	});
	connect(m_more, &QPushButton::clicked, this, [this] { m_host->command(QStringLiteral("more")); });
	const auto open_current = [this] {
		const QListWidgetItem *item = m_stories->currentItem();
		const QString link = item ? item->data(k_link_role).toString() : QString();
		emit open_in_tab(link.isEmpty() ? m_app->source_url(m_source) : QUrl(link));
	};
	connect(m_open, &QPushButton::clicked, this, open_current);
	connect(m_stories, &QListWidget::itemActivated, this, open_current);
	connect(m_store, &message_store::lines_changed, this,
	        [this](const QString &site, const QString &thread) {
		if (site != m_app->id())
			return;
		refresh_sources();
		if (thread == m_source)
			refresh_stories();
	});
	connect(m_app, &feed_app::source_changed, this, [this](const QString &source) {
		m_page_source = source;
		// The page is on the source chosen: now scrolling reads it. On
		// another -- it was still loading when the choice was made, and the
		// command was dropped -- it is sent there again.
		if (source == m_source) {
			if (m_more_left > 0 && !m_auto->isActive())
				m_auto->start();
		} else if (!m_source.isEmpty()) {
			m_host->command(QStringLiteral("source"),
			                QJsonObject{ { QStringLiteral("source"), m_source } });
		}
	});
	connect(m_host, &site_app_host::state_changed, this, &feed_window::show_state);

	show_state(m_host->current());
	for (const QString &s : feed_app::sources()) {
		auto *item = new QListWidgetItem(feed_app::source_title(s), m_sources);
		item->setData(k_source_role, s);
	}
	m_sources->setCurrentRow(0);
}

feed_window::~feed_window() { mark_seen(); }

QDateTime feed_window::seen_until(const QString &source) const {
	const QString mark = m_store->thread(m_app->id(), source).read_up_to;
	if (mark.isEmpty())
		return QDateTime();
	for (const site_line &l : m_store->lines(m_app->id(), source))
		if (l.id == mark)
			return l.when.when;
	return QDateTime();
}

// What was shown counts as seen: the newest story of the source on screen.
void feed_window::mark_seen() {
	if (m_source.isEmpty())
		return;
	const QList<site_line> lines = m_store->lines(m_app->id(), m_source);
	const site_line *newest = nullptr;
	for (const site_line &l : lines)
		if (!newest || l.when.when > newest->when.when)
			newest = &l;
	if (newest)
		m_store->mark_read(m_app->id(), m_source, newest->id);
}

void feed_window::choose(const QString &source) {
	if (source == m_source)
		return;
	mark_seen();
	m_source = source;
	m_since = seen_until(source);
	m_title->setText(feed_app::source_title(source));
	m_more_left = k_auto_more;
	m_auto->stop();
	m_host->command(QStringLiteral("source"), QJsonObject{ { QStringLiteral("source"), source } });
	// Already there, and the page will not say so again: read at once.
	if (m_page_source == source)
		m_auto->start();
	refresh_sources();
	refresh_stories();
}

void feed_window::refresh_sources() {
	for (int i = 0; i < m_sources->count(); ++i) {
		QListWidgetItem *item = m_sources->item(i);
		const QString s = item->data(k_source_role).toString();
		// The source on screen counts against the look it was opened with.
		const QDateTime since = s == m_source ? m_since : seen_until(s);
		int fresh = 0;
		for (const site_line &l : m_store->lines(m_app->id(), s))
			fresh += !since.isValid() || l.when.when > since;
		item->setText(fresh ? QStringLiteral("%1 (%2)").arg(feed_app::source_title(s)).arg(fresh)
		                    : feed_app::source_title(s));
		QFont f = item->font();
		f.setBold(fresh > 0 && s != m_source);
		item->setFont(f);
	}
}

void feed_window::refresh_stories() {
	const QString keep = m_stories->currentItem()
	                         ? m_stories->currentItem()->data(k_link_role).toString()
	                         : QString();
	m_stories->clear();
	QList<site_line> lines = m_store->lines(m_app->id(), m_source);
	std::sort(lines.begin(), lines.end(), [](const site_line &a, const site_line &b) {
		return a.when.when > b.when.when;
	});
	// A favourite's story, met again under Friends or Everything, is marked.
	QSet<QString> favourite;
	if (m_source != QLatin1String("favorites"))
		for (const site_line &l : m_store->lines(m_app->id(), QStringLiteral("favorites")))
			favourite.insert(l.id);
	const QLocale here;
	for (const site_line &l : std::as_const(lines)) {
		const QString star = favourite.contains(l.id) ? QStringLiteral("★ ") : QString();
		// The text is what a screen reader and a copy read; the card is
		// drawn from the roles.
		auto *item = new QListWidgetItem(
		  star + (l.sender.isEmpty() ? QStringLiteral("Someone") : l.sender) +
		    QStringLiteral(" · ") + when_text(l.when.when) +
		    (l.text.isEmpty() ? QString() : QLatin1Char('\n') + l.text),
		  m_stories);
		item->setData(k_link_role, l.link);
		item->setData(feed_cards::author_role, l.sender);
		item->setData(feed_cards::when_role, when_text(l.when.when));
		item->setData(feed_cards::text_role, l.text);
		item->setData(feed_cards::extra_role, l.extra);
		item->setData(feed_cards::fresh_role, !m_since.isValid() || l.when.when > m_since);
		item->setData(feed_cards::star_role, favourite.contains(l.id));
		item->setToolTip(here.toString(l.when.when, QLocale::LongFormat));
		if (!keep.isEmpty() && l.link == keep)
			m_stories->setCurrentItem(item);
	}
	m_note->setText(QStringLiteral("Read-only here: like, comment or share with Open in a Tab. "
	                               "Ads left out this session: %1.")
	                  .arg(m_app->ads_dropped()));
}

// A click on a card's picture, video or link does what it shows; anywhere
// else it chooses the story, as before.
bool feed_window::eventFilter(QObject *watched, QEvent *e) {
	if (watched != m_stories->viewport() || e->type() != QEvent::MouseButtonRelease)
		return QWidget::eventFilter(watched, e);
	const auto *me = static_cast<QMouseEvent *>(e);
	if (me->button() != Qt::LeftButton)
		return false;
	const QPoint pos = me->position().toPoint();
	const QModelIndex index = m_stories->indexAt(pos);
	auto *cards = qobject_cast<feed_cards::delegate *>(m_stories->itemDelegate());
	if (!index.isValid() || !cards)
		return false;
	const feed_cards::layout l = cards->lay_out(m_stories->visualRect(index), m_stories->font(), index);
	const feed_cards::hit h = feed_cards::hit_test(l, pos);
	const QJsonObject x = index.data(feed_cards::extra_role).toJsonObject();
	switch (h.what) {
		case feed_cards::hit::picture: {
			auto *viewer = new feed_cards::picture_viewer(
			  m_images, x.value(QLatin1String("pics")).toArray(), h.index, this);
			viewer->setAttribute(Qt::WA_DeleteOnClose);
			viewer->show();
			return true;
		}
		case feed_cards::hit::video: {
			const QJsonObject v = x.value(QLatin1String("video")).toObject();
			const QUrl file(v.value(QLatin1String("play")).toString());
			const QUrl page(v.value(QLatin1String("page")).toString());
			if (file.isValid() && !file.isEmpty())
				emit play_video(file, page);
			else
				emit open_in_tab(page.isEmpty() ? QUrl(index.data(k_link_role).toString()) : page);
			return true;
		}
		case feed_cards::hit::link:
			emit open_in_tab(QUrl(x.value(QLatin1String("link")).toObject()
			                        .value(QLatin1String("url")).toString()));
			return true;
		case feed_cards::hit::none:
			break;
	}
	return false;
}

void feed_window::show_state(site_app_host::state s) {
	QString text;
	switch (s) {
		case site_app_host::state::stopped:   text = QStringLiteral("Not connected."); break;
		case site_app_host::state::loading:   text = QStringLiteral("Loading the feed…"); break;
		case site_app_host::state::reading:   text = QString(); break;
		case site_app_host::state::needs_you:
			text = QStringLiteral("Facebook wants you to sign in or confirm something. "
			                      "Open it in a tab, then come back.");
			break;
		case site_app_host::state::failed:
			text = QStringLiteral("Facebook's page stopped working. Close this window and "
			                      "open it again.");
			break;
	}
	m_status->setText(text);
	m_status->setVisible(!text.isEmpty());
}
