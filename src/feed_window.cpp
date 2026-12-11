#include "feed_window.h"

#include "feed_app.h"
#include "feed_cards.h"
#include "feed_filter_dialog.h"
#include "feed_judge.h"
#include "feed_ties.h"
#include "message_store.h"
#include "remote_images.h"

#include <QAction>
#include <QDialog>
#include <QHBoxLayout>
#include <QHash>
#include <QInputDialog>
#include <QRandomGenerator>
#include <QMenu>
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
const int k_id_role     = feed_cards::why_role + 1;
const int k_tie_role    = feed_cards::why_role + 2;   // and +3, the list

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
	m_filters = new QPushButton(QStringLiteral("&Filters…"), right);
	m_filters->setToolTip(QStringLiteral("Who, what and which kinds of story are left out"));
	head->addWidget(m_more);
	head->addWidget(m_filters);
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
	m_stories->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_stories, &QWidget::customContextMenuRequested, this, &feed_window::story_menu);
	connect(m_filters, &QPushButton::clicked, this, &feed_window::edit_filters);
	// Kept with the store (message_store::aux): it names friends.
	m_filter.rules = feed_rules::from_json(m_store->aux(m_app->id(), QStringLiteral("filter")));
	m_filter.learner = feed_learner::from_json(m_store->aux(m_app->id(), QStringLiteral("learned")));
	m_judge = new feed_judge(this);
	m_judge->from_json(m_store->aux(m_app->id(), QStringLiteral("judged")));
	// Lists turned on (#feed-ties), grown from Wikidata when due.
	m_lists = new feed_lists(feed_lists::default_dirs(), feed_lists::default_grown(), this);
	connect(m_lists, &feed_lists::changed, this, [this] {
		apply_lists();
		refresh_sources();
		refresh_stories();
	});
	apply_lists();
	if (!m_filter.rules.lists.isEmpty())
		m_lists->want(m_filter.rules.lists.keys());
	connect(m_app, &feed_app::acted, this,
	        [this](const QString &nonce, const QString &what, bool ok, const QString &why) {
		if (nonce.isEmpty() || nonce != m_act_nonce)
			return;
		m_act_nonce.clear();
		m_host->stay_awake(0);
		m_act_status = ok ? (what == QLatin1String("like") ? QStringLiteral("Liked.") : QStringLiteral("Commented."))
		                  : QStringLiteral("Not done: %1.").arg(why);
		if (ok && !why.isEmpty())
			m_act_status = QStringLiteral("Already liked.");
		m_note->setText(m_act_status);
	});
	connect(m_judge, &feed_judge::judged, this, [this] {
		m_store->set_aux(m_app->id(), QStringLiteral("judged"), m_judge->to_json());
		refresh_sources();
		refresh_stories();
	});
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
	auto *left_out = new QListWidgetItem(QStringLiteral("Filtered"), m_sources);
	left_out->setData(k_source_role, QString::fromLatin1(k_filtered));
	left_out->setToolTip(QStringLiteral("What the filters left out, each with why"));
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
	const bool left_out = source == QLatin1String(k_filtered);
	m_title->setText(left_out ? QStringLiteral("Filtered") : feed_app::source_title(source));
	m_more->setEnabled(!left_out);
	m_more_left = left_out ? 0 : k_auto_more;
	m_auto->stop();
	if (!left_out) {
		m_host->command(QStringLiteral("source"), QJsonObject{ { QStringLiteral("source"), source } });
		// Already there, and the page will not say so again: read at once.
		if (m_page_source == source)
			m_auto->start();
	}
	refresh_sources();
	refresh_stories();
}

void feed_window::refresh_sources() {
	QSet<QString> left_out;
	for (int i = 0; i < m_sources->count(); ++i) {
		QListWidgetItem *item = m_sources->item(i);
		const QString s = item->data(k_source_role).toString();
		if (s == QLatin1String(k_filtered)) {
			item->setText(left_out.isEmpty() ? QStringLiteral("Filtered")
			                                 : QStringLiteral("Filtered (%1)").arg(left_out.size()));
			continue;
		}
		// The source on screen counts against the look it was opened with.
		const QDateTime since = s == m_source ? m_since : seen_until(s);
		const QHash<QString, feed_verdict> verdicts = judged(s);
		teach_from_lists(s, verdicts);
		int fresh = 0;
		for (const site_line &l : m_store->lines(m_app->id(), s)) {
			if (verdicts.value(l.id).hidden) {
				left_out.insert(l.id);
				continue;
			}
			fresh += !since.isValid() || l.when.when > since;
		}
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
	// **What is shown, and what was left out and why** (#feed-filter). The
	// Filtered list is every source's left-out stories, once each.
	const bool left_out = m_source == QLatin1String(k_filtered);
	QList<site_line> lines;
	QHash<QString, feed_verdict> verdicts;
	QSet<QString> listed;
	for (const QString &s : left_out ? feed_app::sources() : QStringList{ m_source }) {
		const QHash<QString, feed_verdict> v = judged(s);
		for (const site_line &l : m_store->lines(m_app->id(), s)) {
			const feed_verdict &got = v.value(l.id);
			if (got.hidden != left_out || listed.contains(l.id))
				continue;
			listed.insert(l.id);
			lines << l;
			verdicts.insert(l.id, got);
		}
	}
	std::sort(lines.begin(), lines.end(), [](const site_line &a, const site_line &b) {
		return a.when.when > b.when.when;
	});
	// The person's own words, read by the local model as stories are seen.
	if (!left_out)
		m_judge->want(for_judge(m_source), m_filter.rules.criteria);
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
		const feed_verdict &v = verdicts[l.id];
		if (left_out)
			item->setData(feed_cards::why_role, QStringLiteral("Left out: ") + v.reason);
		else {
			QStringList notes;
			if (!v.echoes.isEmpty())
				notes << QStringLiteral("Also posted by %1.").arg(v.echoes.join(QStringLiteral(", ")));
			if (v.more_that_day > 0)
				notes << QStringLiteral("%1 more from here that day, under Filtered.").arg(v.more_that_day);
			if (!v.marked.isEmpty())
				notes << QStringLiteral("Marked: ") + v.marked;
			if (v.push_folded > 0)
				notes << QStringLiteral("Repeated in %1 more stories (“%2”), under Filtered.")
				           .arg(v.push_folded).arg(v.push);
			if (!notes.isEmpty())
				item->setData(feed_cards::why_role, notes.join(QLatin1Char(' ')));
		}
		item->setData(k_id_role, l.id);
		item->setData(k_tie_role, v.tie);
		item->setData(k_tie_role + 1, v.tie_list);
		item->setToolTip(here.toString(l.when.when, QLocale::LongFormat));
		if (!keep.isEmpty() && l.link == keep)
			m_stories->setCurrentItem(item);
	}
	m_note->setText(QStringLiteral("Read-only here: like, comment or share with Open in a Tab. "
	                               "Ads left out this session: %1.")
	                  .arg(m_app->ads_dropped()));
}

QList<feed_item> feed_window::items_of(const QString &source) const {
	QList<feed_item> out;
	for (const site_line &l : m_store->lines(m_app->id(), source)) {
		feed_item it;
		it.id = l.id;
		it.source = source;
		it.author = l.sender;
		it.text = l.text;
		it.link = l.link;
		it.extra = l.extra;
		it.when = l.when.when;
		out << it;
	}
	return out;
}

QHash<QString, feed_verdict> feed_window::judged(const QString &source) {
	m_filter.model_hides = m_judge->hides(m_filter.rules.criteria);
	// Every other source counts towards a push (#feed-filter): a talking
	// point repeated across Pages and groups is seen in neither alone.
	QList<feed_item> context;
	if (m_filter.rules.push_posters > 1)
		for (const QString &s : feed_app::sources())
			if (s != source)
				context << items_of(s);
	return m_filter.judge(items_of(source), context);
}

void feed_window::set_ai(ai_provider *ai) {
	m_judge->set_ai(ai);
	if (!m_source.isEmpty() && m_source != QLatin1String(k_filtered))
		m_judge->want(for_judge(m_source), m_filter.rules.criteria);
}

// The stories the model is asked about: all of them, or -- the default --
// those the cheap filters are unsure of (#feed-judge).
QList<feed_item> feed_window::for_judge(const QString &source) {
	const QList<feed_item> all = items_of(source);
	if (m_filter.rules.judge_all || m_filter.rules.criteria.trimmed().isEmpty())
		return all;
	const QHash<QString, feed_verdict> v = judged(source);
	QList<feed_item> out;
	for (const feed_item &it : all)
		if (feed_filter::unsure(it, v.value(it.id), m_filter.rules))
			out << it;
	return out;
}

void feed_window::save_filter() {
	// Stories hidden or shown one by one: only those still kept, so the two
	// sets cannot outgrow what the store holds.
	QSet<QString> kept;
	for (const QString &s : feed_app::sources())
		for (const site_line &l : m_store->lines(m_app->id(), s))
			kept.insert(l.id);
	auto prune = [&kept](QSet<QString> &ids) {
		if (ids.size() <= k_ids_max)
			return;
		for (auto it = ids.begin(); it != ids.end();)
			it = kept.contains(*it) ? std::next(it) : ids.erase(it);
	};
	prune(m_filter.rules.hidden_ids);
	prune(m_filter.rules.shown_ids);
	prune(m_filter.rules.taught_ids);
	m_store->set_aux(m_app->id(), QStringLiteral("filter"), m_filter.rules.to_json());
	m_store->set_aux(m_app->id(), QStringLiteral("learned"), m_filter.learner.to_json());
	refresh_sources();
	refresh_stories();
}

// **A list's leaving out teaches Show Less**, once a story: the learned
// filter then knows the shape of what the lists catch, and hides its like
// sooner (holder, 2026-12-05). Kept without redrawing -- this runs while
// drawing.
void feed_window::teach_from_lists(const QString &source, const QHash<QString, feed_verdict> &verdicts) {
	if (!m_filter.rules.lists_teach || m_filter.rules.lists.isEmpty())
		return;
	bool taught = false;
	for (const feed_item &it : items_of(source)) {
		const feed_verdict v = verdicts.value(it.id);
		if (!v.hidden || v.tie_list.isEmpty() || m_filter.rules.taught_ids.contains(it.id))
			continue;
		m_filter.learner.teach(it, true);
		m_filter.rules.taught_ids.insert(it.id);
		taught = true;
	}
	if (!taught)
		return;
	m_store->set_aux(m_app->id(), QStringLiteral("filter"), m_filter.rules.to_json());
	m_store->set_aux(m_app->id(), QStringLiteral("learned"), m_filter.learner.to_json());
}

void feed_window::set_rules(const feed_rules &rules) {
	m_filter.rules = rules;
	save_filter();
}

void feed_window::apply_lists() {
	m_filter.tie_lists.clear();
	for (auto l = m_filter.rules.lists.cbegin(); l != m_filter.rules.lists.cend(); ++l)
		if (const auto x = m_lists->index(l.key()))
			m_filter.tie_lists << x;
}

void feed_window::teach(const QString &story, bool less) {
	for (const QString &s : feed_app::sources())
		for (const feed_item &it : items_of(s))
			if (it.id == story) {
				m_filter.learner.teach(it, less);
				// Asked for more of what was hidden: shown, whatever else says.
				if (!less)
					m_filter.rules.shown_ids.insert(story);
				save_filter();
				return;
			}
}

// **Every way to correct the filter is on the story it got wrong.**
void feed_window::story_menu(const QPoint &at) {
	QListWidgetItem *item = m_stories->itemAt(at);
	if (!item)
		return;
	const QString id = item->data(k_id_role).toString();
	const QString author = item->data(feed_cards::author_role).toString();
	const QJsonObject x = item->data(feed_cards::extra_role).toJsonObject();
	const QString to = x.value(QLatin1String("to")).toString();
	feed_item probe;
	probe.extra = x;
	const QString domain = feed_filter::domain_of(probe);
	const bool left_out = m_source == QLatin1String(k_filtered);
	QMenu menu(this);
	if (left_out) {
		menu.addAction(QStringLiteral("&Show Anyway"), this, [this, id] {
			m_filter.rules.hidden_ids.remove(id);
			m_filter.rules.shown_ids.insert(id);
			save_filter();
		});
		auto unmute = [&](QStringList &list, const QString &name, const QString &label) {
			for (const QString &n : list)
				if (!name.isEmpty() && feed_filter::fold(n) == feed_filter::fold(name)) {
					QStringList *from = &list;
					menu.addAction(label.arg(name), this, [this, from, n] {
						from->removeAll(n);
						save_filter();
					});
					return;
				}
		};
		unmute(m_filter.rules.people, author, QStringLiteral("Unmute %1"));
		unmute(m_filter.rules.places, to, QStringLiteral("Unmute %1"));
		menu.addSeparator();
	}
	// A list's tie is undone on the story it hid or marked, as a mute is.
	const QString tie = item->data(k_tie_role).toString();
	if (const auto x = tie.isEmpty() ? nullptr : m_lists->index(item->data(k_tie_role + 1).toString())) {
		const QString name = x->ties.value(tie).label.isEmpty() ? tie : x->ties.value(tie).label;
		menu.addAction(QStringLiteral("Don't Count %1 for “%2”").arg(name, x->list.name), this, [this, tie] {
			m_filter.rules.ties_off.insert(tie);
			save_filter();
		});
		menu.addSeparator();
	}
	const QString link = item->data(k_link_role).toString();
	if (m_acting && !link.isEmpty() && !left_out) {
		QAction *like = menu.addAction(QStringLiteral("L&ike"), this, [this, link] { act(link, QStringLiteral("like")); });
		QAction *say = menu.addAction(QStringLiteral("&Comment…"), this, [this, link] {
			bool ok = false;
			const QString text = QInputDialog::getMultiLineText(this, QStringLiteral("Comment"),
			                                                    QStringLiteral("Your comment:"), QString(), &ok);
			if (ok && !text.trimmed().isEmpty())
				act(link, QStringLiteral("comment"), text.trimmed());
		});
		like->setEnabled(m_act_nonce.isEmpty());
		say->setEnabled(m_act_nonce.isEmpty());
		menu.addSeparator();
	}
	if (!link.isEmpty()) {
		menu.addAction(QStringLiteral("Read C&omments"), this, [this, id, link, author] {
			open_comments(id, link, author);
		});
	}
	menu.addAction(QStringLiteral("Show &Less Like This"), this, [this, id] { teach(id, true); });
	menu.addAction(QStringLiteral("Show &More Like This"), this, [this, id] { teach(id, false); });
	if (!left_out) {
		menu.addSeparator();
		menu.addAction(QStringLiteral("&Hide This Story"), this, [this, id] {
			m_filter.rules.shown_ids.remove(id);
			m_filter.rules.hidden_ids.insert(id);
			save_filter();
		});
		auto mute = [&](QStringList &list, const QString &name) {
			if (name.isEmpty())
				return;
			for (const QString &n : list)
				if (feed_filter::fold(n) == feed_filter::fold(name))
					return;
			QStringList *into = &list;
			menu.addAction(QStringLiteral("Mute %1").arg(name), this, [this, into, name] {
				*into << name;
				save_filter();
			});
		};
		mute(m_filter.rules.people, author);
		mute(m_filter.rules.places, to);
		mute(m_filter.rules.sites, domain);
	}
	menu.exec(m_stories->viewport()->mapToGlobal(at));
}

QDialog *feed_window::open_comments(const QString &story_id, const QString &story_link,
                                    const QString &title) {
	if (story_id.isEmpty() || story_link.isEmpty())
		return nullptr;
	auto *pane = new QDialog(this);
	pane->setAttribute(Qt::WA_DeleteOnClose);
	pane->setWindowTitle(title.isEmpty() ? QStringLiteral("Comments")
	                                     : QStringLiteral("Comments on %1's story").arg(title));
	pane->resize(560, 640);
	auto *v = new QVBoxLayout(pane);
	auto *state = new QLabel(QStringLiteral("Asking Facebook's page for the comments…"), pane);
	state->setWordWrap(true);
	v->addWidget(state);
	auto *list = new QListWidget(pane);
	list->setObjectName(QStringLiteral("comments"));
	list->setAccessibleName(QStringLiteral("Comments"));
	list->setWordWrap(true);
	list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	list->setSelectionMode(QAbstractItemView::NoSelection);
	v->addWidget(list, 1);
	auto *row = new QHBoxLayout;
	auto *more = new QPushButton(QStringLiteral("Load &More Comments"), pane);
	auto *tab = new QPushButton(QStringLiteral("Open in a &Tab"), pane);
	row->addWidget(more);
	row->addStretch(1);
	row->addWidget(tab);
	v->addLayout(row);

	const QString thread = feed_app::comments_of(story_id);
	auto fill = [this, list, thread] {
		list->clear();
		const QLocale here;
		const QList<site_line> lines = feed_app::threaded(m_store->lines(m_app->id(), thread));
		// Replies already read, per comment: the note under a comment says
		// only what is still on Facebook.
		QHash<QString, int> read;
		for (const site_line &l : lines)
			read[l.extra.value(QLatin1String("parent")).toString()]++;
		for (const site_line &l : lines) {
			const int depth = l.extra.value(QLatin1String("depth")).toInt();
			const int replies = l.extra.value(QLatin1String("replies")).toInt();
			const int unread = replies - read.value(l.id);
			QString text = (l.sender.isEmpty() ? QStringLiteral("Someone") : l.sender) +
			               QStringLiteral(" · ") + when_text(l.when.when) + QLatin1Char('\n') + l.text;
			if (unread > 0)
				text += QStringLiteral("\n(%1 %2 on Facebook)")
				          .arg(unread == replies ? QString::number(replies)
				                                 : QStringLiteral("%1 more").arg(unread))
				          .arg(unread == 1 ? QStringLiteral("reply") : QStringLiteral("replies"));
			auto *item = new QListWidgetItem(QString(depth * 4, QLatin1Char(' ')) + text, list);
			item->setToolTip(here.toString(l.when.when, QLocale::LongFormat));
		}
	};
	fill();
	connect(m_store, &message_store::lines_changed, pane,
	        [this, fill, thread, state, list](const QString &site, const QString &t) {
		if (site != m_app->id() || t != thread)
			return;
		fill();
		state->setText(QStringLiteral("%1 comments read.").arg(list->count()));
	});
	connect(m_app, &feed_app::comments_asked, pane, [state, story_id, list](const QString &s, bool pressed) {
		if (s != story_id)
			return;
		if (!pressed)
			state->setText(list->count()
			                 ? QStringLiteral("%1 comments read; Facebook keeps the rest on its own page "
			                                  "(Open in a Tab).").arg(list->count())
			                 : QStringLiteral("Facebook's page showed no comments to read."));
	});
	const QJsonObject ask{ { QStringLiteral("url"), story_link }, { QStringLiteral("story"), story_id } };
	connect(more, &QPushButton::clicked, pane, [this, ask, state] {
		state->setText(QStringLiteral("Asking for more…"));
		m_host->command(QStringLiteral("comments"), ask);
	});
	connect(tab, &QPushButton::clicked, pane, [this, story_link] { emit open_in_tab(QUrl(story_link)); });
	// Closed, the page goes back to the feed it was reading.
	connect(pane, &QObject::destroyed, this, [this] {
		if (!m_source.isEmpty() && m_source != QLatin1String(k_filtered))
			m_host->command(QStringLiteral("source"), QJsonObject{ { QStringLiteral("source"), m_source } });
	});
	m_host->command(QStringLiteral("comments"), ask);
	pane->show();
	return pane;
}

bool feed_window::act(const QString &story_link, const QString &what, const QString &text) {
	if (!m_acting || !m_act_nonce.isEmpty() || story_link.isEmpty())
		return false;
	m_act_nonce = QString::number(QRandomGenerator::global()->generate64(), 36);
	m_act_status = what == QLatin1String("like") ? QStringLiteral("Liking…") : QStringLiteral("Commenting…");
	m_note->setText(m_act_status);
	m_host->command(QStringLiteral("act"),
	                QJsonObject{ { QStringLiteral("url"), story_link }, { QStringLiteral("what"), what },
	                             { QStringLiteral("text"), text.left(8000) },
	                             { QStringLiteral("nonce"), m_act_nonce } });
	// Drawing until the answer, at most as long as the backstop below: the
	// story's page draws its Like only while it draws at all.
	m_host->stay_awake(45000);
	// The page says within its own twenty seconds; this is the backstop
	// for a page that went away meanwhile.
	const QString nonce = m_act_nonce;
	QTimer::singleShot(45000, this, [this, nonce] {
		if (m_act_nonce == nonce) {
			m_act_nonce.clear();
			m_act_status = QStringLiteral("No answer from Facebook. Look in a tab before trying again.");
			m_note->setText(m_act_status);
		}
	});
	return true;
}

void feed_window::edit_filters() {
	QString why;
	const QString state = m_judge->usable(&why)
	                        ? QString()
	                        : QStringLiteral("Not available now: %1").arg(why);
	feed_filter_dialog d(m_filter.rules, m_filter.learner, state, m_lists, this);
	if (d.exec() != QDialog::Accepted)
		return;
	m_filter.rules = d.rules();
	if (d.forget_learned())
		m_filter.learner.forget();
	apply_lists();
	m_lists->want(m_filter.rules.lists.keys(), d.grow_again());
	save_filter();
}

// A click on a card's picture, video or link does what it shows; anywhere
// else it chooses the story, as before.
// Brought back after the person signed in or answered a check in a tab:
// the hidden page is still on Facebook's sign-in, so it is sent home again.
void feed_window::changeEvent(QEvent *e) {
	if (e->type() == QEvent::ActivationChange && isActiveWindow())
		m_host->retry();
	QWidget::changeEvent(e);
}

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
		case feed_cards::hit::comments:
			open_comments(index.data(k_id_role).toString(), index.data(k_link_role).toString(),
			              index.data(feed_cards::author_role).toString());
			return true;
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
			                      "Open it in a tab, then come back: this window tries "
			                      "again when you do.");
			break;
		case site_app_host::state::failed:
			text = QStringLiteral("Facebook's page stopped working. Close this window and "
			                      "open it again.");
			break;
	}
	m_status->setText(text);
	m_status->setVisible(!text.isEmpty());
}
