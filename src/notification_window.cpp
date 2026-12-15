#include "notification_window.h"

#include "empty_state.h"
#include "flow_layout.h"
#include "notification_filter.h"

#include <cmath>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QEvent>
#include <QHash>
#include <QHeaderView>
#include <QInputDialog>
#include <QLockFile>
#include <QSignalBlocker>
#include <QGroupBox>
#include <QRegularExpression>
#include <QLocale>
#include <QMessageBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#endif

namespace {

#ifdef Q_OS_ANDROID
// The phone's notification volume, as AudioManager has it; -1 where it
// cannot be read.
int notification_volume() {
	const QJniObject ctx(QNativeInterface::QAndroidApplication::context().object());
	const QJniObject audio = ctx.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
	                                              QJniObject::fromString(QStringLiteral("audio")).object<jstring>());
	if (!audio.isValid())
		return -1;
	const jint v = audio.callMethod<jint>("getStreamVolume", "(I)I", jint(5));   // STREAM_NOTIFICATION
	if (QJniEnvironment().checkAndClearExceptions())
		return -1;
	return v;
}

void open_sound_settings() {
	QJniObject intent("android/content/Intent", "(Ljava/lang/String;)V",
	                  QJniObject::fromString(QStringLiteral("android.settings.SOUND_SETTINGS")).object<jstring>());
	intent.callObjectMethod("addFlags", "(I)Landroid/content/Intent;", jint(0x10000000));   // NEW_TASK
	QJniObject ctx(QNativeInterface::QAndroidApplication::context().object());
	ctx.callMethod<void>("startActivity", "(Landroid/content/Intent;)V", intent.object());
	if (QJniEnvironment().checkAndClearExceptions())
		qWarning("notify: the phone's sound settings would not open");
}
#endif

enum column { state, when, times, what, why };

// The verdict's word, kept on the state column for tests and accessibility.
constexpr int k_verdict_role = Qt::UserRole + 1;
// The app's name, drawn as a bold line over the notification's text.
constexpr int k_app_role = Qt::UserRole + 2;
constexpr int k_summary_most = 280;   // characters; the whole text is the tooltip

// **What decided a notification, as an icon** (holder, 2026-12-13: "the
// filter state we set on a notification should be represented by an icon
// and come first"). The marks the person set, and what was learned from
// them, have shapes of their own; a rule's verdict shows the verdict; a
// notification nothing decided has none, so the marked stand out. Drawn
// rather than taken from an icon theme, which a phone does not have.
QIcon state_icon(const QString &kind) {
	static QHash<QString, QIcon> made;
	const auto at = made.constFind(kind);
	if (at != made.cend())
		return *at;
	QPixmap pm(32, 32);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	const QRectF box(4, 4, 24, 24);
	if (kind == QLatin1String("highlighted")) {
		QPainterPath star;
		for (int i = 0; i < 10; ++i) {
			const double pi = 3.14159265358979, r = i % 2 ? 5.5 : 13.0, a = pi / 2 + i * pi / 5;
			const QPointF pt(16 - r * std::cos(a), 17 - r * std::sin(a));
			i ? star.lineTo(pt) : star.moveTo(pt);
		}
		star.closeSubpath();
		p.fillPath(star, QColor(0xf5, 0xb3, 0x01));
	} else if (kind == QLatin1String("banned")) {
		p.setPen(QPen(QColor(0xd3, 0x2f, 0x2f), 3.5));
		p.drawEllipse(box.adjusted(1, 1, -1, -1));
		p.drawLine(QPointF(8.5, 23.5), QPointF(23.5, 8.5));
	} else if (kind == QLatin1String("strengthened") || kind == QLatin1String("weakened")) {
		const bool up = kind == QLatin1String("strengthened");
		QPainterPath arrow;
		arrow.moveTo(16, up ? 5 : 27);
		arrow.lineTo(27, up ? 20 : 12);
		arrow.lineTo(5, up ? 20 : 12);
		arrow.closeSubpath();
		p.fillPath(arrow, up ? QColor(0x2e, 0x9d, 0x48) : QColor(0xe0, 0x7b, 0x00));
	} else if (kind == QLatin1String("loud")) {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xd3, 0x2f, 0x2f));
		p.drawEllipse(box);
		p.setBrush(Qt::white);
		p.drawRoundedRect(QRectF(14.2, 8, 3.6, 11), 1.5, 1.5);
		p.drawEllipse(QRectF(14, 20.5, 4, 4));
	} else if (kind == QLatin1String("hidden")) {
		p.setPen(QPen(QColor(0x80, 0x80, 0x80), 3));
		p.drawEllipse(box.adjusted(2, 2, -2, -2));
		p.drawLine(QPointF(10, 16), QPointF(22, 16));
	} else if (kind == QLatin1String("noise")) {
		p.setPen(QPen(QColor(0x80, 0x80, 0x80), 2.5));
		for (const double y : { 11.0, 18.0, 25.0 }) {
			QPainterPath wave(QPointF(5, y));
			wave.cubicTo(QPointF(10, y - 5), QPointF(13, y + 5), QPointF(16, y));
			wave.cubicTo(QPointF(19, y - 5), QPointF(22, y + 5), QPointF(27, y));
			p.drawPath(wave);
		}
	}
	p.end();
	QIcon icon(pm);
	// On a selected row Qt tints the pixmap with the highlight, and the
	// grey marks all but vanished on it (the phone-width picture,
	// 2026-12-13): selected, they are drawn white; the coloured ones keep
	// their own colours, which a tint would only dull.
	QPixmap chosen = pm;
	if (kind == QLatin1String("hidden") || kind == QLatin1String("noise")) {
		QPainter w(&chosen);
		w.setCompositionMode(QPainter::CompositionMode_SourceIn);
		w.fillRect(chosen.rect(), Qt::white);
	}
	icon.addPixmap(chosen, QIcon::Selected);
	return *made.insert(kind, icon);
}

// **The tier a verdict puts it in**, as the buttons name them.
QString tier_of(const notification_verdict &v) {
	using act = notification_rule::action;
	if (v.act == act::hide)
		return QCoreApplication::translate("notification_window", "Hidden");
	if (v.act == act::leave)
		return QCoreApplication::translate("notification_window", "Shown");
	const int highlight = notification_alert_tone | notification_alert_torch | notification_alert_screen;
	return (v.alert & highlight) ? QCoreApplication::translate("notification_window", "Highlighted")
	                             : QCoreApplication::translate("notification_window", "Audible");
}

// A rule's reach as words: `app "com.shop" channel "com.shop/deals" text
// "sale"` is "app com.shop, channel deals, with "sale" in quotes".
QString reach_in_words(const QString &source) {
	static const QRegularExpression part(QStringLiteral("\\b(app|channel|category|from|text)\\s+\"([^\"]*)\""));
	QStringList said;
	for (auto it = part.globalMatch(source); it.hasNext();) {
		const QRegularExpressionMatch m = it.next();
		const QString field = m.captured(1), value = m.captured(2);
		if (field == QLatin1String("channel"))
			said << QCoreApplication::translate("notification_window", "channel %1").arg(value.section(QLatin1Char('/'), -1));
		else if (field == QLatin1String("text"))
			said << QCoreApplication::translate("notification_window", "with \u201c%1\u201d").arg(value);
		else if (field == QLatin1String("from"))
			said << QCoreApplication::translate("notification_window", "from %1").arg(value);
		else
			said << field + QLatin1Char(' ') + value;
	}
	return said.isEmpty() ? source : said.join(QStringLiteral(", "));
}

// **Why, in words a person reads**: the verdict's reason says it for the
// log ("rule on line 2: hide app com.shop"); the list says whose word it is.
QString plain_reason(const notification_verdict &v) {
	const QString r = v.reason;
	const auto tr_ = [](const char *t) { return QCoreApplication::translate("notification_window", t); };
	QString out;
	if (r.startsWith(QLatin1String("highlighted: ")) || r.startsWith(QLatin1String("banned: ")) ||
	    r.startsWith(QLatin1String("shown: ")))
		out = tr_("Your mark: %1").arg(reach_in_words(r.section(QStringLiteral(": "), 1)));
	else if (r.startsWith(QLatin1String("rule on line ")))
		out = tr_("Your rule on line %1").arg(r.section(QLatin1Char(' '), 3, 3).chopped(1));
	else if (r.startsWith(QLatin1String("strengthened")))
		out = tr_("Learned from More like this");
	else if (r.startsWith(QLatin1String("weakened")))
		out = tr_("Learned from Less like this");
	else if (r.startsWith(QLatin1String("nothing says otherwise")))
		out = tr_("No rule or mark");
	else
		out = r;
	if (r.contains(QLatin1String("it is ongoing")))
		out += tr_("; ongoing, which cannot be hidden");
	return out;
}

// Which icon: a mark or what was learned from marks, else a rule's verdict
// when it is not "left", else noise on the noise list, else none.
QString state_kind(const notification_verdict &v, bool noise) {
	for (const char *k : { "highlighted", "banned", "strengthened", "weakened" })
		if (v.reason.startsWith(QLatin1String(k)))
			return QLatin1String(k);
	if (v.act == notification_rule::action::loud)
		return QStringLiteral("loud");
	if (v.act == notification_rule::action::hide)
		return QStringLiteral("hidden");
	return noise ? QStringLiteral("noise") : QString();
}

// **A wrapped cell's height, measured at its column's width.** A tree
// view asks its delegate for a size with no width to wrap in, so a row was
// as tall as its two-line time and a longer notification or reason lost
// its last lines; this measures the text in the column's width.
//
// **The app is a bold line over the notification** (holder, 2026-12-13:
// "If App, instead of being a separate column was a bold line on top of
// the Notification lines I would have to scroll much less"). A column of
// its own took a phone's width from the text beside it, which then wrapped
// into more lines; a line over the text costs one line a row.
class wrapping_delegate : public QStyledItemDelegate {
public:
	wrapping_delegate(QHeaderView *head, QObject *parent) : QStyledItemDelegate(parent), m_head(head) {}

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
		QSize size = QStyledItemDelegate::sizeHint(option, index);
		if (index.column() != column::what && index.column() != column::why)
			return size;
		const int margin = 2 * text_margin(option) + 2;
		const int width = m_head->sectionSize(index.column()) - margin;
		if (width <= 0)
			return size;
		const QRect text = option.fontMetrics.boundingRect(QRect(0, 0, width, 1 << 20), Qt::TextWordWrap,
		                                                   index.data(Qt::DisplayRole).toString());
		const int app = index.data(k_app_role).toString().isEmpty() ? 0 : QFontMetrics(app_font(option)).lineSpacing();
		size.setHeight(qMax(size.height(), app + text.height() + margin));
		return size;
	}

	void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
		const QString app = index.data(k_app_role).toString();
		if (app.isEmpty()) {
			QStyledItemDelegate::paint(p, option, index);
			return;
		}
		QStyleOptionViewItem opt = option;
		initStyleOption(&opt, index);
		const QString text = opt.text;
		opt.text.clear();
		const QWidget *w = opt.widget;
		QStyle *style = w ? w->style() : QApplication::style();
		// Background, selection and focus as any cell has them; the two
		// lines drawn over it, in the colour the style would have used.
		style->drawControl(QStyle::CE_ItemViewItem, &opt, p, w);
		const int m = text_margin(opt);
		const QRect r = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, w).adjusted(m, m, -m, -m);
		const QPalette::ColorGroup group = !(opt.state & QStyle::State_Enabled) ? QPalette::Disabled
		                                 : (opt.state & QStyle::State_Active)    ? QPalette::Normal
		                                                                         : QPalette::Inactive;
		const QPalette::ColorRole role =
		  (opt.state & QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text;
		p->save();
		p->setPen(opt.palette.color(group, role));
		const QFont bold = app_font(opt);
		p->setFont(bold);
		const QFontMetrics bm(bold);
		p->drawText(QRect(r.left(), r.top(), r.width(), bm.lineSpacing()), Qt::AlignLeft | Qt::AlignVCenter,
		            bm.elidedText(app, Qt::ElideRight, r.width()));
		p->setFont(opt.font);
		p->drawText(r.adjusted(0, bm.lineSpacing(), 0, 0), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, text);
		p->restore();
	}

private:
	static int text_margin(const QStyleOptionViewItem &option) {
		return (option.widget ? option.widget->style() : QApplication::style())
		         ->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, option.widget) + 1;
	}
	static QFont app_font(const QStyleOptionViewItem &option) {
		QFont f = option.font;
		f.setBold(true);
		return f;
	}

	QHeaderView *m_head;
};

// The app as a row has room for: the last part of its package, the rest
// in the tooltip -- com.samsung.android.app.smartcapture is a column alone.
QString app_short(const QString &package) {
	const QString last = package.section(QLatin1Char('.'), -1);
	return last.size() >= 3 || !package.contains(QLatin1Char('.')) ? last : package.section(QLatin1Char('.'), -2);
}

QString verdict_word(notification_rule::action a) {
	return a == notification_rule::action::loud ? QStringLiteral("loud")
	     : a == notification_rule::action::hide ? QStringLiteral("hidden")
	                                            : QStringLiteral("left");
}

QString summary_of(const notification_record &n) {
	QString text = n.title;
	const QString body = (n.messages.isEmpty() ? n.text : n.messages.last().text).simplified();
	if (!body.isEmpty())
		text += (text.isEmpty() ? QString() : QStringLiteral(": ")) + body;
	return text.simplified();
}

// The reaches offered, in the order a person narrows them; the second is
// the word `notification_apply_mark` reads.
const QList<QPair<QString, QString>> k_reaches{
	{ QStringLiteral("Like this one"), QString() },
	{ QStringLiteral("From this sender"), QStringLiteral("from") },
	{ QStringLiteral("On this channel"), QStringLiteral("channel") },
	{ QStringLiteral("The whole app"), QStringLiteral("app") },
	{ QStringLiteral("Containing these words:"), QStringLiteral("words") },
};

}  // namespace

notification_window::notification_window(notification_store *store, QWidget *parent)
  : QDialog(parent), m_store(store) {
	setWindowTitle(QStringLiteral("Notifications"));
	setObjectName(QStringLiteral("notification_window"));
	auto *box = new QVBoxLayout(this);
	// **The phone's own sound, when it is still on**: the tiers make Hydra
	// the one that sounds, so a phone still sounding its notifications
	// gives every one, left ones included (#notification-tiers).
	m_sound_note = new QWidget(this);
	m_sound_note->setObjectName(QStringLiteral("notification_sound_note"));
	auto *note_row = new QHBoxLayout(m_sound_note);
	note_row->setContentsMargins(0, 0, 0, 0);
	auto *note = new QLabel(tr("The phone's own notification sound is on, so every notification still sounds, the "
	                           "ones Hydra leaves silent included. Turn the Notifications volume down to nothing, "
	                           "and Notification vibration off, in the phone's sound settings: Highlight and "
	                           "Audible are then the only ones heard and felt."),
	                        m_sound_note);
	note->setWordWrap(true);
	note_row->addWidget(note, 1);
	auto *open_sound = new QPushButton(tr("Sound &Settings"), m_sound_note);
	note_row->addWidget(open_sound);
	box->addWidget(m_sound_note);
	m_sound_note->hide();
#ifdef Q_OS_ANDROID
	connect(open_sound, &QPushButton::clicked, this, [] { open_sound_settings(); });
	// Back from the settings, it is read again.
	connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState st) {
		if (st == Qt::ApplicationActive)
			check_sound();
	});
	check_sound();
#endif
	auto *tabs = new QTabWidget(this);
	box->addWidget(tabs, 1);

	// --- History ---------------------------------------------------------
	auto *history = new QWidget(tabs);
	auto *hv = new QVBoxLayout(history);
	m_search = new QLineEdit(history);
	m_search->setObjectName(QStringLiteral("notification_search"));
	m_search->setPlaceholderText(tr("Search: words, or app:shop from:mamma is:hidden group:none after:2026-12-01"));
	m_search->setClearButtonEnabled(true);
	hv->addWidget(m_search);
	m_search_problems = new QLabel(history);
	m_search_problems->setObjectName(QStringLiteral("notification_search_problems"));
	m_search_problems->setWordWrap(true);
	m_search_problems->hide();
	hv->addWidget(m_search_problems);

	// **Two lists, one switch**: what is worth sorting, and the noise.
	m_which = new QTabBar(history);
	m_which->setObjectName(QStringLiteral("notification_which"));
	m_which->addTab(QStringLiteral("To sort"));
	m_which->addTab(state_icon(QStringLiteral("noise")), QStringLiteral("Noise"));
	m_which->setExpanding(false);
	m_which->setDrawBase(false);
	auto *which_row = new QHBoxLayout;
	which_row->addWidget(m_which);
	which_row->addStretch(1);
	m_group = new QComboBox(history);
	m_group->setObjectName(QStringLiteral("notification_group"));
	m_group->setToolTip(tr("Show one group, as the Rules tab's group lines file them"));
	m_group->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	which_row->addWidget(m_group);
	m_order = new QComboBox(history);
	m_order->setObjectName(QStringLiteral("notification_order"));
	m_order->addItem(tr("Newest first"), QStringLiteral("newest"));
	m_order->addItem(tr("Loudest first"), QStringLiteral("loudest"));
	m_order->setToolTip(tr("Loudest first: highlighted, then audible, shown and hidden, each by what was "
	                       "learned, then by time"));
	which_row->addWidget(m_order);
	hv->addLayout(which_row);

	m_list = new QTreeWidget(history);
	m_list->setObjectName(QStringLiteral("notification_list"));
	m_list->setHeaderLabels({ QString(), tr("When"), QStringLiteral("\u00d7"), tr("Notification"),
	                          tr("Tier, and why") });
	m_list->headerItem()->setToolTip(column::state, tr("What decided it"));
	// The count of times is under the time, not a column of its own.
	m_list->setColumnHidden(column::times, true);
	m_list->setRootIsDecorated(false);
	m_empty = new empty_state(m_list, this);
	m_list->setAlternatingRowColors(true);
	// **Lines that wrap, not a row a screen and a half wide** (holder,
	// 2026-12-13: "allow certain (not all) multiline fields"). The
	// notification and why it went where it did wrap in the width they are
	// given, the app a bold line over the notification; the time is two
	// lines, the hour over the day. The rest keep to one line.
	m_list->setWordWrap(true);
	m_list->setUniformRowHeights(false);
	m_list->setTextElideMode(Qt::ElideNone);
	m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	QHeaderView *head = m_list->header();
	head->setStretchLastSection(false);
	head->setMinimumSectionSize(24);
	for (const int c : { int(column::state), int(column::when), int(column::times) })
		head->setSectionResizeMode(c, QHeaderView::ResizeToContents);
	head->setSectionResizeMode(column::what, QHeaderView::Stretch);
	head->setSectionResizeMode(column::why, QHeaderView::Interactive);
	m_list->setItemDelegate(new wrapping_delegate(head, m_list));
	connect(head, &QHeaderView::sectionResized, m_list, [list = m_list](int c) {
		if (c == column::what || c == column::why)
			QTimer::singleShot(0, list, [list] { list->doItemsLayout(); });
	});
	m_list->viewport()->installEventFilter(this);
	hv->addWidget(m_list, 1);
	m_count = new QLabel(history);
	m_count->setObjectName(QStringLiteral("notification_count"));
	hv->addWidget(m_count);

	// **What to do with the chosen notification, in rows that say what each
	// is** (holder, 2026-12-15: "fix the notification config UI, it is
	// terrible" -- nine buttons of one weight in a row, the reach apart from
	// them): what it applies to; the tier to make it; what to teach; and
	// the sorting that changes nothing about how it sounds.
	auto *actions_box = new QGroupBox(tr("The chosen notification"), history);
	auto *av = new QVBoxLayout(actions_box);
	auto *marks = new QHBoxLayout;
	auto *reach_label = new QLabel(tr("&Applies to:"), actions_box);
	m_reach = new QComboBox(actions_box);
	m_reach->setObjectName(QStringLiteral("notification_reach"));
	for (const auto &r : k_reaches)
		m_reach->addItem(r.first, r.second);
	reach_label->setBuddy(m_reach);
	m_words = new QLineEdit(actions_box);
	m_words->setObjectName(QStringLiteral("notification_reach_words"));
	m_words->setPlaceholderText(tr("words that make it this kind"));
	m_words->setEnabled(false);
	marks->addWidget(reach_label);
	marks->addWidget(m_reach);
	marks->addWidget(m_words, 1);
	av->addLayout(marks);
	const QList<QPair<QString, QString>> actions{
		{ tr("&Highlight"), QStringLiteral("highlight") },
		{ tr("A&udible"), QStringLiteral("audible") },
		{ tr("Sh&own"), QStringLiteral("show") },
		{ tr("&Hidden"), QStringLiteral("ban") },
		{ tr("&Follow the rules"), QStringLiteral("unmark") },
		{ tr("&More like this"), QStringLiteral("strengthen") },
		{ tr("&Less like this"), QStringLiteral("weaken") },
		{ QStringLiteral("&Noise"), QStringLiteral("noise") },
		{ QStringLiteral("&Varies"), QStringLiteral("varies") },
		{ tr("&Group..."), QStringLiteral("group") },
	};
	const QStringList tips{
		tr("The loud one: what the Rules tab's boxes say -- unless changed the alarm tone, a repeating buzz, the "
		   "torch and the screen's frame, until it is answered. Wins over Hidden."),
		tr("A normal notification's sound once and a buzz, as the phone's sound mode allows -- for a phone whose "
		   "own notification sound is off."),
		tr("Shown silently, even where a rule would hide it."),
		tr("Taken out of the phone's notifications, unless something you highlighted keeps it."),
		tr("Take back every mark that reaches this one -- highlight, audible, shown, hidden, noise -- and what "
		   "was learned from More and Less like this."),
		tr("Teach Hydra: more like this. Once it is sure, from three or more, a tier up."),
		tr("Teach Hydra: less like this. Once it is sure, from three or more, a tier down."),
		tr("Move it to the noise list, out of the way of sorting. It sounds, shows or hides as before."),
		tr("One notification whose words change -- a song, a file, a count -- kept as one row with each copy's "
		   "words. What a person sent stays its own."),
		tr("File it under a group, which the list can show alone. Changes nothing about how it sounds."),
	};
	QHash<QString, QPushButton *> placed;
	for (int i = 0; i < actions.size(); ++i) {
		auto *b = new QPushButton(actions.at(i).first, history);
		b->setObjectName(QStringLiteral("mark_") + actions.at(i).second);
		b->setToolTip(tips.at(i));
		b->setEnabled(false);
		const QString word = actions.at(i).second;
		placed.insert(word, b);
		m_mark_buttons << b;
		if (word == QLatin1String("noise")) {
			m_noise = b;
			// On the noise tab the same button takes it back.
			connect(b, &QPushButton::clicked, this,
			        [this] { mark(m_which->currentIndex() == 1 ? QStringLiteral("not-noise") : QStringLiteral("noise")); });
		} else if (word == QLatin1String("group")) {
			connect(b, &QPushButton::clicked, this, &notification_window::group_this);
		} else if (word == QLatin1String("varies")) {
			m_varies = b;
			connect(b, &QPushButton::clicked, this, [this] {
				mark(m_varies->property("taking_back").toBool() ? QStringLiteral("not-varies")
				                                                : QStringLiteral("varies"));
			});
		} else {
			connect(b, &QPushButton::clicked, this, [this, word] { mark(word); });
		}
	}

	// The rows, each with what it is for.
	const auto row = [&](const QString &label, const QStringList &words) {
		auto *line = new flow_layout;
		auto *l = new QLabel(label, actions_box);
		l->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("Applies to:  ")));
		line->addWidget(l);
		for (const QString &w : words)
			if (QPushButton *b = placed.value(w))
				line->addWidget(b);
		av->addLayout(line);
	};
	row(tr("Make it:"), { "highlight", "audible", "show", "ban", "unmark" });
	row(tr("Teach:"), { "strengthen", "weaken" });
	row(tr("Sort:"), { "noise", "varies", "group" });
	hv->addWidget(actions_box);
	tabs->addTab(history, QStringLiteral("&History"));

	// --- Rules -----------------------------------------------------------
	auto *rules = new QWidget(tabs);
	auto *rv = new QVBoxLayout(rules);
	// **Three parts, the most used first** (holder, 2026-12-15: "it is
	// terrible" -- a paragraph of syntax over an editor, the boxes on one
	// unframed line, and marks that could not be taken back here).
	auto *alert_box = new QGroupBox(tr("What Highlight does on the phone"), rules);
	auto *marks_box = new QGroupBox(tr("Your marks"), rules);
	auto *write_box = new QGroupBox(tr("Rules you write"), rules);
	auto *wv = new QVBoxLayout(write_box);
	auto *help_row = new QHBoxLayout;
	auto *rules_help = new QLabel(tr("One a line, for example: hide app com.shop -- loud audible app com.chat -- "
	                                 "group Deliveries app com.post*. The stronger wins: loud, then leave, then "
	                                 "hide."),
	                              write_box);
	rules_help->setWordWrap(true);
	help_row->addWidget(rules_help, 1);
	auto *syntax = new QPushButton(tr("S&yntax..."), write_box);
	connect(syntax, &QPushButton::clicked, this, [this] {
		QMessageBox::information(this, tr("Rules"),
		  tr("One rule a line: loud, leave or hide, then fields and patterns -- app, channel, category, from, "
		     "text; a word, a \"phrase\" or a /pattern/. The stronger wins: loud over leave over hide.\n\n"
		     "What a loud one does on the phone may follow the word: loud audible app com.chat is a normal "
		     "notification's sound and buzz; loud highlight app com.door the bells and whistles; or the effects "
		     "by name -- tone, chime, vibrate, torch, screen, quiet.\n\n"
		     "group NAME, then fields and patterns, files what matches under a group.\n\n"
		     "forget 90d, forget 2GB, each with a search after it, forget old notifications.\n\n"
		     "alert, then effects, says what a plain Highlight does."));
	});
	help_row->addWidget(syntax);
	wv->addLayout(help_row);
	m_rules = new QPlainTextEdit(rules);
	m_rules->setObjectName(QStringLiteral("notification_rules_edit"));
	m_rules->setPlaceholderText(QStringLiteral("hide app com.shop.*\nloud app com.shop.* text \"has shipped\"\n"
	                                           "forget 365d"));
	wv->addWidget(m_rules, 2);
	m_rule_problems = new QListWidget(rules);
	m_rule_problems->setObjectName(QStringLiteral("notification_rule_problems"));
	m_rule_problems->setMaximumHeight(m_rule_problems->fontMetrics().height() * 6);
	wv->addWidget(m_rule_problems);
	// **What a loud one does, as boxes** rather than a line to remember
	// the words of: a click writes the `alert` line into the text above,
	// saved with the rest, and the text sets the boxes as it is typed.
	auto *alert_row = new flow_layout;

	// What a plain Highlight does: the `alert` line. The button puts back
	// the highlight's own.
	auto *tier_highlight = new QPushButton(tr("As a hi&ghlight"), rules);
	tier_highlight->setObjectName(QStringLiteral("notification_alert_tier_highlight"));
	tier_highlight->setToolTip(tr("The alarm tone and the buzz over and over, the torch and the frame, until it "
	                              "is answered or five minutes have gone"));
	alert_row->addWidget(tier_highlight);
	const struct { const char *name, *text, *tip; int flag; } effects[] = {
		{ "notification_alert_chime", QT_TR_NOOP("&Chime"),
		  QT_TR_NOOP("The notification sound, once, at the alarm volume"), notification_alert_chime },
		{ "notification_alert_vibrate", QT_TR_NOOP("Vi&brate"),
		  QT_TR_NOOP("A short buzz; with the tone, over and over. As an alarm vibrates, so it is felt with the "
		             "phone's notification vibration off"), notification_alert_vibrate },
		{ "notification_alert_tone", QT_TR_NOOP("Alarm t&one"),
		  QT_TR_NOOP("The alarm tone, looping, on the alarm stream, which silent mode does not quiet"),
		  notification_alert_tone },
		{ "notification_alert_torch", QT_TR_NOOP("Flash the &torch"),
		  QT_TR_NOOP("Two short flashes every second and a half"), notification_alert_torch },
		{ "notification_alert_screen", QT_TR_NOOP("Frame the scr&een"),
		  QT_TR_NOOP("On a locked phone, a black screen with a band of the app's colour pulsing round its edge; "
		             "a tap on it shows the notification"), notification_alert_screen },
	};
	for (const auto &e : effects) {
		auto *c = new QCheckBox(tr(e.text), rules);
		c->setObjectName(QLatin1String(e.name));
		c->setToolTip(tr(e.tip));
		m_effects << qMakePair(c, e.flag);
	}
	const auto set_tier = [this](int alert) {
		m_showing_alert = true;
		for (const auto &e : std::as_const(m_effects))
			e.first->setChecked(alert & e.second);
		m_showing_alert = false;
		write_alert();
	};
	connect(tier_highlight, &QPushButton::clicked, this, [set_tier] { set_tier(k_notification_alert_highlight); });
	for (const auto &e : std::as_const(m_effects)) {
		QCheckBox *c = e.first;
		alert_row->addWidget(c);
		connect(c, &QCheckBox::toggled, this, &notification_window::write_alert);
	}
#ifdef Q_OS_ANDROID
	// Tried as ticked, for five seconds: the same code a loud one runs.
	auto *try_alert = new QPushButton(QStringLiteral("Tr&y"), rules);
	connect(try_alert, &QPushButton::clicked, this, [this] {
		const int alert = effects_ticked();
		const char *cls = "se/vibes/hydra/LoudAlert";
		QJniObject::callStaticMethod<void>(cls, "start", "(Landroid/content/Context;Ljava/lang/String;I)V",
		                                   QNativeInterface::QAndroidApplication::context().object(),
		                                   QJniObject::fromString(QStringLiteral("try")).object<jstring>(),
		                                   jint(alert));
		QJniEnvironment().checkAndClearExceptions();
		QTimer::singleShot(5000, qApp, [cls] {
			QJniObject::callStaticMethod<void>(cls, "stop", "(Ljava/lang/String;)V",
			                                   QJniObject::fromString(QStringLiteral("try")).object<jstring>());
			QJniEnvironment().checkAndClearExceptions();
		});
	});
	alert_row->addWidget(try_alert);
#endif
	auto *alert_layout = new QVBoxLayout(alert_box);
	alert_layout->addLayout(alert_row);
	auto *audible_note = new QLabel(tr("Audible is always a normal notification's sound once and a buzz, as the "
	                                   "phone's sound mode allows."), alert_box);
	// Wrapped, or its width is the narrowest the window can be: 620 pixels
	// on a phone held upright, wider than its screen.
	audible_note->setWordWrap(true);
	alert_layout->addWidget(audible_note);
	m_save = new QPushButton(QStringLiteral("Sa&ve Rules"), rules);
	m_save->setObjectName(QStringLiteral("notification_rules_save"));
	m_save->setEnabled(false);
	auto *save_row = new QHBoxLayout;
	save_row->addStretch(1);
	save_row->addWidget(m_save);
	wv->addLayout(save_row);
	auto *mv = new QVBoxLayout(marks_box);
	m_marks = new QListWidget(marks_box);
	m_marks->setObjectName(QStringLiteral("notification_marks"));
	mv->addWidget(m_marks, 1);
	auto *remove = new QPushButton(tr("&Remove the mark"), marks_box);
	remove->setObjectName(QStringLiteral("notification_mark_remove"));
	remove->setEnabled(false);
	auto *remove_row = new QHBoxLayout;
	remove_row->addStretch(1);
	remove_row->addWidget(remove);
	mv->addLayout(remove_row);
	connect(m_marks, &QListWidget::currentRowChanged, remove, [remove](int r) { remove->setEnabled(r >= 0); });
	connect(remove, &QPushButton::clicked, this, [this] {
		QListWidgetItem *item = m_marks->currentItem();
		if (!item)
			return;
		const QString line = item->data(Qt::UserRole).toString();
		QString why;
		const std::unique_ptr<QLockFile> held = m_store->lock(&why);
		if (!held || !m_store->refresh(&why)) {
			show_error(tr("Not removed: %1").arg(why));
			return;
		}
		m_store->filter.remove_mark(line);
		if (!m_store->save_state(&why)) {
			show_error(tr("Not removed: %1").arg(why));
			return;
		}
		qInfo("notify: a mark removed: %s", qPrintable(line));
		show_error(QString());
		refresh();
	});
	rv->addWidget(alert_box);
	rv->addWidget(marks_box, 1);
	rv->addWidget(write_box, 2);
	tabs->addTab(rules, QStringLiteral("&Rules"));

	m_error = new QLabel(this);
	m_error->setObjectName(QStringLiteral("notification_error"));
	m_error->setWordWrap(true);
	m_error->hide();
	box->addWidget(m_error);
	auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
	box->addWidget(bb);

	connect(m_search, &QLineEdit::textChanged, this, &notification_window::refresh);
	connect(m_group, &QComboBox::activated, this, [this] { refresh(); });
	connect(m_order, &QComboBox::activated, this, [this] { refresh(); });
	connect(m_which, &QTabBar::currentChanged, this, [this](int i) {
		m_noise->setText(i == 1 ? QStringLiteral("Not &Noise") : QStringLiteral("&Noise"));
		m_list->setCurrentItem(nullptr);
		refresh();
	});
	connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *now) {
		for (QPushButton *b : std::as_const(m_mark_buttons))
			b->setEnabled(now != nullptr);
		show_varies(now);
	});
	connect(m_reach, &QComboBox::currentIndexChanged, this, [this](int i) {
		m_words->setEnabled(m_reach->itemData(i).toString() == QLatin1String("words"));
	});
	connect(m_rules, &QPlainTextEdit::textChanged, this, &notification_window::check_rules);
	connect(m_save, &QPushButton::clicked, this, &notification_window::save_rules);

	m_rules->setPlainText(m_store->rules_text);
	check_rules();               // an empty text sends no change, and the boxes want setting
	m_save->setEnabled(false);   // setPlainText counted as an edit
	refresh();
	resize(900, 600);
}

bool notification_window::eventFilter(QObject *watched, QEvent *event) {
	if (watched == m_list->viewport() && event->type() == QEvent::Resize)
		fit_why();
	return QDialog::eventFilter(watched, event);
}

void notification_window::fit_why() {
	const int room = m_list->viewport()->width();
	const int wanted = fontMetrics().averageCharWidth() * 22;
	const int width = qBound(fontMetrics().averageCharWidth() * 8, qMin(wanted, room / 4), wanted);
	if (m_list->header()->sectionSize(column::why) == width)
		return;
	m_list->header()->resizeSection(column::why, width);
}

// Varies, or Not Varies on a row a Varies mark made one; on what is a
// status by its own kind, or what a person sent, there is nothing to say.
void notification_window::show_varies(QTreeWidgetItem *row) {
	const notification_entry *e =
	  row ? m_store->history.find(row->data(column::state, Qt::UserRole).toString()) : nullptr;
	const bool marked = e && e->status && !e->record.is_status();
	m_varies->setProperty("taking_back", marked);
	m_varies->setText(marked ? QStringLiteral("Not &Varies") : QStringLiteral("&Varies"));
	m_varies->setEnabled(e && !e->record.is_status() && !e->record.from_person());
}

void notification_window::check_sound() {
#ifdef Q_OS_ANDROID
	const int volume = notification_volume();
	if (volume > 0)
		qInfo("notify: the phone's notification volume is %d, so what Hydra leaves still sounds; said so", volume);
	m_sound_note->setVisible(volume > 0);
#endif
}

void notification_window::show_error(const QString &text) {
	m_error->setText(text);
	m_error->setVisible(!text.isEmpty());
}

void notification_window::refresh() {
	const QString keep_id = m_list->currentItem() ? m_list->currentItem()->data(column::state, Qt::UserRole).toString()
	                                              : QString();
	const bool noise_list = m_which->currentIndex() == 1;
	const notification_query q = notification_query::parse(m_search->text());
	m_search_problems->setText(q.problems.join(QLatin1Char('\n')));
	m_search_problems->setVisible(!q.problems.isEmpty());
	m_list->clear();
	const notification_filter &f = m_store->filter;
	const QList<notification_entry> &all = m_store->history.entries();
	QList<const notification_entry *> rows;
	int other = 0;   // matching, on the other list
	// The group shown: none chosen is all of them; "\x01" is those in none.
	const QString group = m_group->currentData().toString();
	QHash<QString, int> in_group;
	int in_none = 0, before_group = 0;
	for (const notification_entry &e : all)
		if (q.problems.isEmpty() && q.matches(e, f)) {
			if (f.is_noise(e.record) != noise_list) {
				++other;
				continue;
			}
			++before_group;
			const QString g = f.rules.group_of(e.record);
			if (g.isEmpty())
				++in_none;
			else
				++in_group[g];
			if (group.isEmpty() || (group == QLatin1String("\x01") ? g.isEmpty() : g == group))
				rows << &e;
		}
	{
		const QSignalBlocker quiet(m_group);
		m_group->clear();
		m_group->addItem(tr("All groups (%1)").arg(before_group), QString());
		for (const QString &g : f.rules.group_names())
			m_group->addItem(QStringLiteral("%1 (%2)").arg(g).arg(in_group.value(g)), g);
		if (!f.rules.group_names().isEmpty())
			m_group->addItem(tr("In no group (%1)").arg(in_none), QStringLiteral("\x01"));
		const int at = m_group->findData(group);
		m_group->setCurrentIndex(at < 0 ? 0 : at);
		m_group->setVisible(m_group->count() > 1);
	}
	if (m_order->currentData().toString() == QLatin1String("loudest")) {
		// The verdict's rank is its tier and what was learned (`judge`).
		QHash<const notification_entry *, double> rank;
		for (const notification_entry *e : std::as_const(rows))
			rank.insert(e, f.judge(e->record).rank);
		std::stable_sort(rows.begin(), rows.end(), [&rank](const notification_entry *a, const notification_entry *b) {
			const double ra = rank.value(a), rb = rank.value(b);
			return ra != rb ? ra > rb : a->last() > b->last();
		});
	} else {
		std::sort(rows.begin(), rows.end(),
		          [](const notification_entry *a, const notification_entry *b) { return a->last() > b->last(); });
	}
	QList<QTreeWidgetItem *> items;
	QTreeWidgetItem *current = nullptr;
	for (const notification_entry *e : std::as_const(rows)) {
		const notification_verdict v = f.judge(e->record);
		const notification_record latest = e->latest();
		auto *item = new QTreeWidgetItem;
		const QString kind = state_kind(v, noise_list);
		if (!kind.isEmpty())
			item->setIcon(column::state, state_icon(kind));
		item->setData(column::state, Qt::UserRole, e->id);
		item->setData(column::state, k_verdict_role, verdict_word(v.act));
		item->setToolTip(column::state, verdict_word(v.act) + QStringLiteral(": ") + v.reason);
		const QDateTime at = QDateTime::fromMSecsSinceEpoch(e->last());
		const QDate today = QDate::currentDate();
		const QString day = at.date() == today ? tr("Today")
		                  : at.date() == today.addDays(-1) ? tr("Yesterday")
		                  : QLocale().toString(at.date(), QLocale::ShortFormat);
		const int posts = int(e->times.size());
		item->setText(column::when, QLocale().toString(at.time(), QLocale::ShortFormat) + QLatin1Char('\n') + day +
		                              (posts > 1 ? QStringLiteral("\n\u00d7%1").arg(posts) : QString()));
		item->setToolTip(column::when, at.toString(QStringLiteral("yyyy-MM-dd HH:mm")) +
		                                 (posts > 1 ? tr(", posted %n times", nullptr, posts) : QString()));
		item->setText(column::times, posts > 1 ? QString::number(posts) : QString());
		item->setData(column::what, k_app_role,
		              e->record.app.isEmpty() ? app_short(e->record.package) : e->record.app);
		QString what = summary_of(latest);
		if (what.size() > k_summary_most)
			what = what.left(k_summary_most - 1) + QChar(0x2026);
		item->setText(column::what, what);
		// A variable's values, newest first, under its whole text.
		QString tip = e->record.package + QStringLiteral("\n\n") + latest.all_text();
		if (e->varies() && e->record.is_status()) {
			// A status's whole text varies: what it said, each once.
			QStringList seen;
			for (int i = int(e->values.size()) - 1; i >= 0 && seen.size() < 12; --i) {
				const QString said = summary_of(e->record_at(i));
				if (!seen.contains(said))
					seen << said;
			}
			tip += QStringLiteral("\n\nWhat it said, newest first:\n") + seen.join(QLatin1Char('\n'));
		} else if (e->varies()) {
			QStringList seen;
			for (int i = int(e->values.size()) - 1; i >= 0 && seen.size() < 12; --i)
				seen << e->values.at(i).join(QLatin1Char('/'));
			tip += QStringLiteral("\n\nIts numbers, newest first: ") + seen.join(QStringLiteral(", "));
		}
		item->setToolTip(column::what, tip);
		const QString filed = f.rules.group_of(e->record);
		const QString plain = plain_reason(v);
		const QString why = filed.isEmpty() ? plain : filed + QStringLiteral(" \u00b7 ") + plain;
		item->setData(column::why, k_app_role, tier_of(v));
		item->setText(column::why, why);
		item->setToolTip(column::why, tier_of(v) + QStringLiteral(": ") + v.reason);
		items << item;
		if (e->id == keep_id)
			current = item;
	}
	m_list->addTopLevelItems(items);
	if (current)
		m_list->setCurrentItem(current);
	m_count->setText(QStringLiteral("%1 of %2").arg(rows.size()).arg(all.size()));
	const int sorting = noise_list ? other : int(rows.size()), noisy = noise_list ? int(rows.size()) : other;
	m_which->setTabText(0, QStringLiteral("To sort (%1)").arg(sorting));
	m_which->setTabText(1, QStringLiteral("Noise (%1)").arg(noisy));
	if (m_noise && m_list->currentItem() == nullptr)
		m_noise->setEnabled(false);
	if (m_varies)
		show_varies(m_list->currentItem());
	// **What an empty list means, and where the rows come from.** It opened
	// as a bare table, which said nothing to a new user about whose
	// notifications these are (2026-12-11, the walk). A search that matched
	// nothing is a different empty, and is said as one.
#ifdef Q_OS_ANDROID
	const QString none = QStringLiteral(
	  "No notifications kept yet.\n\nOnce Hydra has notification access, "
	  "what arrives is listed here, with what the rules did with it.");
#else
	const QString none = QStringLiteral(
	  "No notifications kept yet.\n\nThis lists a phone's notifications "
	  "and what the rules did with them. Hydra keeps them on the phone "
	  "itself; to read a phone's here, run\nadb shell dumpsys notification "
	  "--noredact | hydra --sort-notifications --keep");
#endif
	m_empty->set_text(all.isEmpty() ? none
	                  : other > 0 && q.problems.isEmpty()
	                      ? (noise_list ? QStringLiteral("Nothing here is noise.") : QStringLiteral("Everything here is noise."))
	                      : QStringLiteral("Nothing matches the search."));
	m_marks->clear();
	for (const QString &line : f.marks()) {
		const QString word = line.section(QLatin1Char(' '), 0, 0);
		const bool audible = line.startsWith(QLatin1String("loud audible "));
		const QString tier = word == QLatin1String("hide") ? tr("Hidden")
		                   : word == QLatin1String("leave") ? tr("Shown")
		                   : audible ? tr("Audible") : tr("Highlighted");
		auto *item = new QListWidgetItem(QStringLiteral("%1 \u2014 %2").arg(tier, reach_in_words(line)), m_marks);
		item->setData(Qt::UserRole, line);
		item->setToolTip(line);
	}
}

void notification_window::mark(const QString &what) {
	QTreeWidgetItem *item = m_list->currentItem();
	if (!item)
		return;
	const QString id = item->data(column::state, Qt::UserRole).toString();
	QString reach = m_reach->currentData().toString();
	if (reach == QLatin1String("words")) {
		reach = m_words->text().trimmed();
		if (reach.isEmpty()) {
			show_error(QStringLiteral("Say which words make it this type, or choose another reach."));
			return;
		}
	}
	// What another process wrote since the window loaded comes in first,
	// or saving would undo it (notification_store::lock).
	QString why;
	const std::unique_ptr<QLockFile> held = m_store->lock(&why);
	if (!held || !m_store->refresh(&why)) {
		show_error(QStringLiteral("Not marked: ") + why);
		return;
	}
	const notification_entry *e = m_store->history.find(id);
	if (!e) {
		show_error(QStringLiteral("Not marked: it has been forgotten since."));
		refresh();
		return;
	}
	if (what == QLatin1String("not-noise") && e->record.ongoing) {
		show_error(QStringLiteral("It is ongoing, and what is ongoing is always noise: it can be neither hidden "
		                          "nor marked."));
		return;
	}
	// A row Varies made one stands for every copy: "like this one" is all
	// of them, not the one whose title it happens to show.
	if (reach.isEmpty() && e->status && !e->record.is_status())
		reach = QStringLiteral("channel");
	const QStringList varied = m_store->filter.varies();
	const notification_record record = e->record;
	notification_apply_mark(m_store->filter, record, what, reach);
	bool ok = m_store->save_state(&why);
	// What varies decides the ids: the history is read again by them, and
	// the row kept chosen under the id it has now.
	if (ok && m_store->filter.varies() != varied) {
		ok = m_store->retake_ids(&why);
		if (ok && m_list->currentItem())
			m_list->currentItem()->setData(column::state, Qt::UserRole, m_store->history.id_of(record));
	}
	show_error(ok ? QString() : why);
	refresh();
}

// **Filed under a group**: a group line written into the rules, with the
// reach the row of boxes says, and saved as the rules are.
void notification_window::group_this() {
	QTreeWidgetItem *item = m_list->currentItem();
	if (!item)
		return;
	const notification_entry *e = m_store->history.find(item->data(column::state, Qt::UserRole).toString());
	if (!e)
		return;
	const QString how = m_reach->currentData().toString();
	using r = notification_filter::reach;
	QString scope;
	if (how == QLatin1String("words")) {
		if (m_words->text().trimmed().isEmpty()) {
			show_error(tr("Say which words make it this type, or choose another reach."));
			return;
		}
		scope = notification_filter::scope_of(e->record, r::words, m_words->text());
	} else {
		scope = notification_filter::scope_of(e->record, how == QLatin1String("app") ? r::app
		                                                : how == QLatin1String("channel") ? r::channel
		                                                : how == QLatin1String("from") ? r::from
		                                                                               : r::narrowest);
	}
	bool ok = false;
	const QString name = QInputDialog::getItem(this, tr("Group"), tr("File it under the group:"),
	                                           m_store->filter.rules.group_names(), 0, true, &ok)
	                       .trimmed();
	if (!ok || name.isEmpty())
		return;
	QString n = name;
	n.remove(QLatin1Char('"'));
	// What another process wrote since comes in first, then the line is
	// added to it (notification_store::lock).
	QString why;
	const std::unique_ptr<QLockFile> held = m_store->lock(&why);
	if (!held || !m_store->refresh(&why)) {
		show_error(tr("Not filed: %1").arg(why));
		return;
	}
	QString text = m_store->rules_text;
	if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
		text += QLatin1Char('\n');
	text += QStringLiteral("group \"%1\" %2\n").arg(n, scope);
	if (!m_store->save_rules(text, &why)) {
		show_error(tr("Not filed: %1").arg(why));
		return;
	}
	qInfo("notify: filed under the group \"%s\": %s", qPrintable(n), qPrintable(scope));
	show_error(QString());
	m_rules->setPlainText(m_store->rules_text);
	m_save->setEnabled(false);
	refresh();
}

void notification_window::check_rules() {
	const notification_rules r = notification_rules::parse(m_rules->toPlainText());
	m_rule_problems->clear();
	m_rule_problems->addItems(r.problems);
	m_rule_problems->setVisible(!r.problems.isEmpty());
	m_save->setEnabled(m_rules->toPlainText() != m_store->rules_text);
	m_showing_alert = true;
	for (const auto &e : std::as_const(m_effects))
		e.first->setChecked(r.alert & e.second);
	m_showing_alert = false;
}

int notification_window::effects_ticked() const {
	int alert = 0;
	for (const auto &e : m_effects)
		if (e.first->isChecked())
			alert |= e.second;
	return alert;
}

// Replaces the `alert` line that counts, or adds one at the end: a file
// with none follows the default, and only a click pins it.
void notification_window::write_alert() {
	if (m_showing_alert)
		return;
	const int alert = effects_ticked();
	const QString line = QStringLiteral("alert ") + notification_alert_words(alert);
	QString text = m_rules->toPlainText();
	const int at = notification_rules::parse(text).alert_line;
	if (at > 0) {
		QStringList lines = text.split(QLatin1Char('\n'));
		lines[at - 1] = line;
		text = lines.join(QLatin1Char('\n'));
	} else {
		if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
			text += QLatin1Char('\n');
		text += line + QLatin1Char('\n');
	}
	m_rules->setPlainText(text);
}

void notification_window::save_rules() {
	QString why;
	const std::unique_ptr<QLockFile> held = m_store->lock(&why);
	if (!held || !m_store->refresh(&why) || !m_store->save_rules(m_rules->toPlainText(), &why)) {
		show_error(QStringLiteral("The rules were not saved: ") + why);
		return;
	}
	show_error(QString());
	m_save->setEnabled(false);
	refresh();
}
