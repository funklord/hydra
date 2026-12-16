// The settings page for the link to a phone (phone_link.h). One page with two
// halves, chosen by the build: the desktop finds a phone, the phone lets a
// computer find it and is where it is let in.
#include "phone_link.h"
#include "settings_ui.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#ifdef Q_OS_ANDROID
#include "android_intents.h"
#endif

namespace {

// Four groups of four, as a person compares them.
QString grouped(const QString &fingerprint) {
	QStringList out;
	for (int i = 0; i < fingerprint.size(); i += 4)
		out << fingerprint.mid(i, 4).toUpper();
	return out.join(QLatin1Char(' '));
}

}  // namespace

QWidget *phone_link_page(phone_link *link) {
	if (!link)
		return nullptr;
	auto *page = new QWidget;
	page->setObjectName("page_phone");
	auto *col = new QVBoxLayout(page);
	auto *note = settings_ui::dim_label(QString(), page);
	note->setObjectName("phone_link_note");
	const auto tell = [note](const QString &text) {
		note->setText(text);
		note->setVisible(!text.isEmpty());
	};
	tell(QString());
	QObject::connect(link, &phone_link::said, page, [tell](const QString &text, bool) { tell(text); });

#ifdef Q_OS_ANDROID
	col->addWidget(settings_ui::section_heading(phone_link::tr("Calls from your computer"), page));
	col->addWidget(settings_ui::dim_label(
	  phone_link::tr("Click a phone number in Hydra on your computer and this phone asks whether to call it. "
	                 "Needs Hydra's notification access, and Android's permission to place calls."), page));
	auto *offer = new QPushButton(phone_link::tr("Let my computer find this phone"), page);
	auto *forget = new QPushButton(phone_link::tr("Forget all computers"), page);
	auto *asking = new QWidget(page);
	auto *ask_col = new QVBoxLayout(asking);
	ask_col->setContentsMargins(0, 8, 0, 8);
	auto *who = new QLabel(asking);
	who->setWordWrap(true);
	auto *yes = new QPushButton(phone_link::tr("Let it in"), asking);
	auto *no = new QPushButton(phone_link::tr("Turn it away"), asking);
	ask_col->addWidget(who);
	ask_col->addWidget(yes);
	ask_col->addWidget(no);
	asking->hide();
	col->addWidget(offer);
	col->addWidget(note);
	col->addWidget(asking);
	col->addWidget(forget);
	QObject::connect(offer, &QPushButton::clicked, page, [link, tell] {
		tell(phone_link::tr("Starting..."));
		android_intents::serve_phone_link(true);
		link->offer();
	});
	QObject::connect(forget, &QPushButton::clicked, page, [link, asking, tell] {
		link->stop_joining();
		asking->hide();
		android_intents::serve_phone_link(false);
		tell(phone_link::tr("Forgotten. No computer can ask this phone to call."));
	});
	QObject::connect(link, &phone_link::waiting, page, [who, asking](const QStringList &keys) {
		asking->setVisible(!keys.isEmpty());
		if (keys.isEmpty() || who->property("key").toString() == keys.first())
			return;
		who->setProperty("key", keys.first());
		who->setText(phone_link::tr("A computer asks to be let in. Its Hydra shows this key:\n%1")
		               .arg(grouped(keys.first().left(16))));
	});
	QObject::connect(yes, &QPushButton::clicked, page, [link, who, asking] {
		asking->hide();
		link->let_in(who->property("key").toString());
	});
	QObject::connect(no, &QPushButton::clicked, page, [link, who, asking] {
		asking->hide();
		link->turn_away(who->property("key").toString());
	});
	QObject::connect(page, &QObject::destroyed, link, [link] { link->end_offer(); });
#else
	col->addWidget(settings_ui::section_heading(phone_link::tr("Call from your phone"), page));
	col->addWidget(settings_ui::dim_label(
	  phone_link::tr("Click a phone number on a page and your phone asks whether to call it. On the phone, open "
	                 "Hydra's Settings > Phone and choose Let my computer find this phone. Both have to be on the "
	                 "same network."), page));
	auto *state = new QLabel(page);
	state->setWordWrap(true);
	auto *find = new QPushButton(phone_link::tr("Find my phone"), page);
	find->setObjectName("phone_link_find");
	auto *list = new QListWidget(page);
	list->setMaximumHeight(5 * list->fontMetrics().height() + 8);
	list->hide();
	auto *pair = new QPushButton(phone_link::tr("Pair with the chosen phone"), page);
	pair->hide();
	auto *forget = new QPushButton(phone_link::tr("Forget the phone"), page);
	forget->setObjectName("phone_link_forget");
	auto *buttons = new QHBoxLayout;
	buttons->addWidget(find);
	buttons->addWidget(forget);
	buttons->addStretch(1);
	col->addWidget(state);
	col->addLayout(buttons);
	col->addWidget(list);
	col->addWidget(pair);
	col->addWidget(note);
	const auto show_state = [link, state, forget] {
		state->setText(link->paired() ? phone_link::tr("Paired with %1.").arg(link->phone_name())
		                              : phone_link::tr("No phone is paired: a phone number goes to this system's "
		                                               "own program for them."));
		forget->setVisible(link->paired());
	};
	show_state();
	auto *offered = new QList<phone_link::found_phone>;
	QObject::connect(page, &QObject::destroyed, link, [offered, link] {
		delete offered;
		link->stop_joining();
	});
	auto *own = new QString;
	QObject::connect(page, &QObject::destroyed, link, [own] { delete own; });
	QObject::connect(link, &phone_link::own_fingerprint, page, [own](const QString &f) { *own = f; });
	QObject::connect(find, &QPushButton::clicked, page, [link, list, pair, tell] {
		list->hide();
		pair->hide();
		tell(phone_link::tr("Looking..."));
		link->look();
	});
	QObject::connect(link, &phone_link::found, page,
	                 [offered, list, pair, tell](const QList<phone_link::found_phone> &phones) {
		*offered = phones;
		list->clear();
		for (const phone_link::found_phone &p : phones)
			list->addItem(phone_link::tr("%1 -- key %2").arg(p.name, grouped(p.fingerprint)));
		list->setVisible(!phones.isEmpty());
		pair->setVisible(!phones.isEmpty());
		if (!phones.isEmpty())
			list->setCurrentRow(0);
		tell(phones.isEmpty() ? phone_link::tr("No phone answered. On the phone, choose Let my computer find this "
		                                       "phone, and check that both are on the same network.")
		                      : QString());
	});
	QObject::connect(pair, &QPushButton::clicked, page, [link, offered, list, own, tell] {
		const int row = list->currentRow();
		if (row < 0 || row >= offered->size())
			return;
		tell(phone_link::tr("On %1, choose Let it in, if it shows this key: %2")
		       .arg(offered->at(row).name, grouped(*own)));
		link->join(offered->at(row));
	});
	QObject::connect(link, &phone_link::joined, page, [list, pair, show_state, tell](const QString &) {
		list->hide();
		pair->hide();
		show_state();
		tell(phone_link::tr("Paired. Click a phone number on a page to try it."));
	});
	QObject::connect(forget, &QPushButton::clicked, page, [link, show_state, tell] {
		link->forget();
		show_state();
		tell(phone_link::tr("Forgotten here. On the phone, Forget all computers does the same there."));
	});
#endif
	col->addStretch(1);
	return page;
}
