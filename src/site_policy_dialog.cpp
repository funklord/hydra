#include "site_policy_dialog.h"
#include "qtkit/qtkit_finger.h"
#include "policy_engine.h"
#include "policy.h"

#include <QVBoxLayout>
#include <QGridLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QComboBox>
#include <QHostAddress>
#include <QStandardItemModel>
#include <QLabel>
#include <QFrame>
#include <QFont>
#include <QtGlobal>
#include <QList>

#include <cstring>
#include <iterator>

using policy::feature;
using policy::setting;

namespace {

// **`ask` was missing from both of these and that was not a display bug.**
// The combo had three entries, `ask` fell into the `default:` arm and drew as
// "Default", and the moment anybody touched that row it was written back as
// `unset`. So a site the person had chosen to be asked about silently became a
// site on the global default, and nothing said so.
int setting_to_index(setting s) {
	switch (s) {
		case setting::allow: return 1;
		case setting::block: return 2;
		case setting::ask:   return 3;
		default:             return 0;  // unset
	}
}

setting index_to_setting(int i) {
	switch (i) {
		case 1:  return setting::allow;
		case 2:  return setting::block;
		case 3:  return setting::ask;
		default: return setting::unset;
	}
}

}  // namespace

namespace {

struct shield_row { policy::feature f; const char *group; };

// **The order this panel is read in, which the enum was never meant to
// supply.** It used to draw one row per feature in declaration order, so
// fifteen controls arrived as a flat wall with the camera three rows from the
// referer header and no indication that any of them were related.
//
// The last group is a request rather than a taxonomy, and it is worth being
// accurate about why it exists. These three are *rule-driven*: what they reach
// depends on data that may be thin or absent, where everything above them is
// enforced directly by the engine or by this program. Measured rather than
// assumed -- `ads` consults a built-in host check and then a filter list that
// is empty until somebody imports one, and `cookie_notices` runs from
// `site_rules::defaults()` plus whatever has been added since. `popups` is the
// exception in the group: it is enforced outright in `main_window`, needs no
// list, and sits here because it belongs with the other two in a reader's mind
// rather than in the implementation's.
constexpr shield_row k_shield_layout[] = {
	{ policy::feature::javascript,          "Content" },
	{ policy::feature::images,              "Content" },
	{ policy::feature::autoplay,            "Content" },
	{ policy::feature::media_detect,        "Content" },
	{ policy::feature::sponsor_skip,        "Content" },
	// With Content rather than with the capabilities: it changes what the site
	// is told about the browser, which decides what it serves.
	{ policy::feature::desktop_site,        "Content" },

	{ policy::feature::camera,              "Camera, microphone and screen" },
	{ policy::feature::microphone,          "Camera, microphone and screen" },
	// Third in this group rather than appended to it: the heading has said
	// "and screen" since before there was a feature for it, and a reader
	// looking for screen sharing looks next to the camera.
	{ policy::feature::screen_share,        "Camera, microphone and screen" },
	{ policy::feature::geolocation,         "Camera, microphone and screen" },
	{ policy::feature::notifications,       "Camera, microphone and screen" },
	{ policy::feature::clipboard_read,      "Camera, microphone and screen" },
	{ policy::feature::pointer_lock,        "Camera, microphone and screen" },

	{ policy::feature::cookies,             "Cookies and site data" },
	{ policy::feature::third_party_cookies, "Cookies and site data" },

	{ policy::feature::referer,             "Sent with requests" },
	{ policy::feature::webrtc_local,        "Sent with requests" },
	{ policy::feature::fingerprinting,      "Sent with requests" },
	{ policy::feature::autofill,            "Sent with requests" },
	{ policy::feature::extractor_fetch,     "Sent with requests" },

	{ policy::feature::ads,                 "Blocking that needs rules" },
	{ policy::feature::popups,              "Blocking that needs rules" },
	{ policy::feature::cookie_notices,      "Blocking that needs rules" },
};

// **A hand-written list under a name that quantifies is a claim that ages.**
// A feature added to the enum and not to this table simply stops appearing in
// the panel, silently, because no assertion can fail about a row nobody wrote.
// So the table is checked against the enum: every feature exactly once.
//
// This paragraph used to end by saying `settings_dialog`'s equivalent table
// was "missing four features today, and nothing reports it". That was true
// when it was written and has not been for some time -- that page grew its
// own completeness check, and both are compile-time now. The sentence is
// rewritten rather than struck through: a gap claim that outlives its gap
// sends the next reader at work already done, and it is the one kind of
// sentence whose falsifier is a commit nobody connects to it.
constexpr bool layout_covers_every_feature() {
	bool seen[static_cast<size_t>(policy::feature::count)] = {};
	for (const shield_row &r : k_shield_layout) {
		const size_t i = static_cast<size_t>(r.f);
		if (i >= std::size(seen) || seen[i])
			return false;      // out of range, or listed twice
		seen[i] = true;
	}
	for (const bool one : seen)
		if (!one)
			return false;
	return true;
}

// **A compile error rather than a warning nobody reads.** This was a
// `qWarning` at construction, which is the right thing to say and the wrong
// place to say it: the panel is built when somebody opens the shield, the
// message goes to stderr, and the cost of being wrong is a per-site control
// that silently does not exist. Nothing in the suite constructed this dialog
// either, so the check had never been seen to fire.
//
// The pairing is between two lists in one translation unit, which is what a
// static assertion can see -- the same move `policy.cpp` makes for the enum
// and its words table, and for the same reason.
static_assert(layout_covers_every_feature(),
               "every policy::feature needs exactly one row in "
               "k_shield_layout");

}  // namespace

site_policy_dialog::site_policy_dialog(policy_engine *engine, QWidget *parent)
  : QDialog(parent), m_engine(engine) {
#ifdef Q_OS_ANDROID
	// **A plain dialog on a phone.** It fills the screen there, so there is no
	// outside to tap, and a dropdown inside a popup was closed by Qt while its
	// list stayed drawn: taps went through it to the rows beneath, and nothing
	// on it could be picked (emulator, 2026-11-05). Done and Back leave it.
	setWindowFlags(Qt::Dialog);
#else
	setWindowFlags(Qt::Popup);
#endif
	setWindowTitle("Site controls");

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(12, 12, 12, 12);
	outer->setSpacing(8);

	m_host_label = new QLabel(this);
	QFont hf = m_host_label->font();
	hf.setBold(true);
	m_host_label->setFont(hf);
	outer->addWidget(m_host_label);

	m_scope = new QComboBox(this);
	m_scope->setObjectName("scope");
	// **No label of its own** -- `m_host_label` above is the hostname in bold,
	// not a caption for this choice -- so the name goes on the control. Its
	// items are "This host", "This domain" and "Global default", which a
	// reader would otherwise hear with nothing saying what they apply to.
	m_scope->setAccessibleName("These settings apply to");
	m_scope->addItem("This host");
	m_scope->addItem("This domain");
	m_scope->addItem("Global default");
	connect(m_scope, &QComboBox::currentIndexChanged,
	         this, &site_policy_dialog::on_scope_changed);
	outer->addWidget(m_scope);

	auto *line = new QFrame(this);
	line->setFrameShape(QFrame::HLine);
	outer->addWidget(line);

	auto *grid = new QGridLayout;
	grid->setHorizontalSpacing(12);
	grid->setVerticalSpacing(4);
	m_combos.resize(policy::feature_count());

	// Checked here rather than trusted: the cost of the table being short by one
	// is a control that silently cannot be reached from the shield, which is
	// exactly the failure that is invisible from inside the dialog.
	int row = 0;
	const char *open_group = nullptr;
	for (const shield_row &r : k_shield_layout) {
		if (!open_group || std::strcmp(open_group, r.group) != 0) {
			auto *head = new QLabel(r.group, this);
			QFont f = head->font();
			f.setBold(true);
			head->setFont(f);
			// Air above every heading but the first, so the groups read as
			// groups rather than as a list with some bold entries in it.
			if (open_group)
				grid->setRowMinimumHeight(row++, 10);
			grid->addWidget(head, row++, 0, 1, 2);
			open_group = r.group;
		}
		const int i = static_cast<int>(r.f);
		// **Kept, so it can be the combo's buddy.** As a temporary this
		// label was drawn and nothing else: a `QComboBox` announces its
		// current item, so twenty rows of these read as "Allow", "Block",
		// "Allow" with nothing saying which feature each one is about.
		// Measured across every dialog -- this one held 21 of the 22 unnamed
		// combos in the program.
		//
		// The settings dialog presents the same choices and is fine, because
		// `QFormLayout::addRow` sets the buddy for it. A grid does not, so
		// this says it.
		auto *feature_label = new QLabel(policy::feature_label(r.f), this);
		grid->addWidget(feature_label, row, 0);

		auto *combo = new QComboBox(this);
		// Text set by `refresh_default_labels()`, because what this entry
		// means depends on the global default and that changes under us.
		combo->addItem("Default");
		// Qt's own policy measures once, which would be this short word.
		combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
		combo->addItem("Allow");
		combo->addItem("Block");
		// **Present on every row, enabled on six.** Greyed rather than absent:
		// a combo whose entry
		// count depends on the row makes every index mean something different
		// per row, and `setting_to_index` above would have to know which. The
		// list that decides is `policy::can_ask`, which answers from the same
		// table the prompt takes its words from -- so a feature is offerable
		// here exactly when there is a sentence to put in front of somebody.
		combo->addItem("Ask");
		// The label beside it names it, rather than a second copy of the
		// same string on the combo.
		feature_label->setBuddy(combo);
		if (!policy::can_ask(r.f))
			if (auto *m = qobject_cast<QStandardItemModel *>(combo->model()))
				if (QStandardItem *it = m->item(3))
					it->setEnabled(false);
		// **A control that changes nothing is worse than one that is not there,
		// and this is one on the desktop.** `set_desktop_site` is a no-op
		// outside Android: the desktop's user agent already says X11 Linux, so
		// the request is satisfied before anybody asks it. Left visible so the
		// panel is the same shape on both platforms and a policy file written
		// on one reads sensibly on the other, but greyed and with the reason on
		// it, rather than accepting an answer nothing acts on.
#ifndef Q_OS_ANDROID
		if (r.f == policy::feature::desktop_site) {
			combo->setEnabled(false);
			combo->setToolTip("Only meaningful on a phone. This build already "
			                   "asks as a desktop.");
		}
#else
		// **The mirror of the line above, for the platform that cannot do
		// it.** Android's WebView exposes no `getDisplayMedia` and grants
		// only `RESOURCE_VIDEO_CAPTURE` and `RESOURCE_AUDIO_CAPTURE`, so
		// there is no screen to pick and nothing reads the picker: measured,
		// `android_view` stores the chooser the seam hands it and never
		// consults it once. Left visible and greyed for the same reason
		// `desktop_site` is on the desktop -- the panel keeps its shape and a
		// policy file written on one platform still reads sensibly on the
		// other -- rather than accepting an answer nothing acts on.
		if (r.f == policy::feature::screen_share) {
			combo->setEnabled(false);
			combo->setToolTip("Not available on this platform. Android's "
			                   "WebView has no screen sharing to allow.");
		}
		// The same again: the WebView has no setting to give this to.
		if (r.f == policy::feature::webrtc_local) {
			combo->setEnabled(false);
			combo->setToolTip("Not available on this platform. Android's "
			                   "WebView decides this by itself.");
		}
		// Built for the desktop engine only, so far: the WebView has its
		// own way into a page's main world and nothing puts the noise there.
		if (r.f == policy::feature::fingerprinting) {
			combo->setEnabled(false);
			combo->setToolTip("Not available on this platform yet: Android "
			                   "pages read this machine exactly.");
		}
#endif
		connect(combo, &QComboBox::currentIndexChanged,
		         this, [this, i](int) { on_feature_changed(i); });
		m_combos[i] = combo;
		grid->addWidget(combo, row, 1);
		++row;
	}
	// **The rows scroll, because there are twenty of them and a phone has 640
	// pixels.** Measured: the layout asks for 814 tall, `android_dialogs` hands
	// the dialog the screen and the grid is squeezed below its own minimum. It
	// still fits today, with the last row flush against the bottom edge and no
	// margin at all -- two features were added to this panel in one afternoon,
	// and the next one would push a control off the screen silently.
	//
	// A scroll area rather than a smaller font or a second column: the panel is
	// a list of decisions somebody reads down, and both alternatives make it
	// harder to read in order to avoid scrolling, which is the wrong trade on
	// the surface where these decisions are actually made.
	//
	// `setWidgetResizable` so the rows follow the width -- without it the
	// viewport keeps the grid at its own width and a narrow phone gets a
	// horizontal scrollbar under a vertical one.
	auto *rows = new QWidget(this);
	rows->setLayout(grid);
	auto *scroll = new QScrollArea(this);
	m_scroll = scroll;
	scroll->setObjectName("shield_scroll");
	scroll->setWidget(rows);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	qtkit_scroll_by_finger(scroll);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	outer->addWidget(scroll, 1);

	// **A way out that can be seen.**
	//
	// This is a `Qt::Popup`, and on a desktop that is enough: clicking anywhere
	// else dismisses it, which is what a popup is for and why it has never
	// carried a button. On a phone it was a trap -- the outside tap did not
	// reach it (fixed in `main_window`'s filter, but only for builds that have
	// the fix) and the hardware Back was the only exit, which is not a thing a
	// panel should require somebody to know.
	//
	// Reported as "no button to close shield menu", which is the plainest
	// possible description of a dead end.
	//
	// Outside the scroll area, so it stays put while the rows move under it: a
	// close button that scrolls away is the same defect wearing a button.
	auto *done = new QPushButton("Done", this);
	done->setObjectName("shield_done");
	done->setDefault(true);
	connect(done, &QPushButton::clicked, this, &QWidget::close);
	outer->addWidget(done);
}

void site_policy_dialog::set_host(const QString &host) {
	m_host = host;

	// **With no page there is no site to have a rule about**, and the two site
	// scopes then resolve to an empty pattern -- which `set_setting` will
	// happily store, leaving a rule keyed on nothing that matches nothing and
	// can only be found by reading policy.ini. So they are disabled and the
	// scope falls back to the global defaults, which are still meaningful and
	// still worth being able to edit from here.
	const bool have_site = !host.isEmpty();
	// **An address has no subdomains, so "This domain" has nothing to offer.**
	// `etld_plus_one` is last-two-labels by its own account, and for
	// `192.168.1.10` that is `1.10` -- so this scope would write `*.1.10`, a
	// rule matching nothing real, stored and listed as though it governed the
	// box the person was looking at. The exact-host scope above it is the one
	// that works for an address, and it is left alone.
	//
	// Reachable rather than theoretical: a media server on the LAN reached by
	// address is a case this browser supports on purpose, and the shield is
	// where somebody would go to let it do something.
	const bool have_domain = have_site && QHostAddress(host).isNull();
	m_host_label->setText(have_site
	                          ? host
	                          : QStringLiteral("No page open \u2014 global defaults"));
	for (int i = 0; i < 2; ++i) {
		// Disabled through the model, which is how a QComboBox greys one entry
		// rather than removing it: the choice stays visible, so it is clear
		// that per-site rules exist and simply have nothing to apply to.
		if (auto *m = qobject_cast<QStandardItemModel *>(m_scope->model()))
			if (QStandardItem *it = m->item(i))
				it->setEnabled(i == 0 ? have_site : have_domain);
	}
	if (!have_site)
		m_scope->setCurrentIndex(2);
	else if (!have_domain && m_scope->currentIndex() == 1)
		// Not to the global default, which would silently widen what the next
		// edit applies to: the host scope is the narrower of the two that
		// still mean something here.
		m_scope->setCurrentIndex(0);

	m_scope->setItemText(1, have_domain
	                            ? "This domain (*." +
	                                  policy_engine::etld_plus_one(host) + ")"
	                            : QStringLiteral("This domain"));
	repopulate();

	// **A popup does not hand focus to a child, and a dialog does.** With
	// `Qt::Popup` set, nothing in here had it -- so this panel of fifteen
	// controls opened with no focus ring anywhere and no entry point for
	// anybody not using a pointer. The scope selector is the right place to
	// land: it decides what everything below it applies to, so reading it
	// first is the order the panel is meant to be used in.
	m_scope->setFocus(Qt::PopupFocusReason);
}

QString site_policy_dialog::current_pattern() const {
	switch (m_scope->currentIndex()) {
		case 0:  return m_host;
		case 1:  return "*." + policy_engine::etld_plus_one(m_host);
		default: return QString();  // global
	}
}

void site_policy_dialog::repopulate() {
	m_populating = true;
	const bool global = (m_scope->currentIndex() == 2);
	const QString pattern = current_pattern();
	for (int i = 0; i < policy::feature_count(); ++i) {
		const feature f = static_cast<feature>(i);
		setting s = global ? m_engine->chosen_default(f)
		                   : m_engine->setting_for(pattern, f);
		m_combos[i]->setCurrentIndex(setting_to_index(s));
	}
	refresh_default_labels();
	m_populating = false;
}

// **"Default" on its own does not tell anybody anything.** Every other entry
// in these boxes states an outcome -- Allow, Block -- and the one that is
// selected for most sites most of the time stated only that a choice had not
// been made. Whether that meant the scripts ran was a fact held one dialog
// away, on the settings page, per feature, and the shield is exactly where
// somebody is standing when they want to know.
//
// It cannot be written once at construction: it is the *global default* that
// decides, that is editable from this same dialog's third scope and from the
// settings page, and a label baked in at build time would go stale the moment
// either changed.
void site_policy_dialog::refresh_default_labels() {
	const bool global = (m_scope->currentIndex() == 2);
	for (int i = 0; i < policy::feature_count() && i < m_combos.size(); ++i) {
		const feature f = static_cast<feature>(i);
		// In the global scope "Default" follows the build; for a site, this
		// browser's own default.
		const setting d = global ? m_engine->built_in_default(f)
		                         : m_engine->global_default(f);
		// "allowed"/"blocked" rather than "enabled"/"disabled": the entries
		// below it say Allow and Block, and one concept wants one word.
		// Three defaults to name now, not two. It read `block ? blocked :
		// allowed`, which would have called an `ask` default "allowed" -- the
		// one word of the three that is actively wrong, since a site left on
		// that default gets a prompt and may well end up refused.
		m_combos[i]->setItemText(
		  0, d == setting::block ? QStringLiteral("Default (blocked)")
		     : d == setting::ask ? QStringLiteral("Default (ask each time)")
		                          : QStringLiteral("Default (allowed)"));

	}

	// **As wide as what the rows now say.** A scroll area with no horizontal bar
	// asks for no width of its own, so "Default (ask each time)" was cut to
	// "Default" on every row. A size and not a minimum: a phone must still be able
	// to squeeze this, where a combo's arrow opens the whole text.
	if (m_scroll && m_scroll->widget()) {
		// The grid keeps the size it worked out before these texts were set.
		m_scroll->widget()->layout()->invalidate();
		const int want = m_scroll->widget()->sizeHint().width() +
		                 m_scroll->verticalScrollBar()->sizeHint().width();
		const int around = sizeHint().width() - m_scroll->sizeHint().width();
		resize(qMax(width(), want + qMax(0, around)), sizeHint().height());
	}
}

void site_policy_dialog::on_scope_changed() {
	repopulate();
}

void site_policy_dialog::on_feature_changed(int feature_index) {
	if (m_populating || feature_index < 0 || feature_index >= m_combos.size())
		return;
	const feature f = static_cast<feature>(feature_index);
	const setting s = index_to_setting(m_combos[feature_index]->currentIndex());

	if (m_scope->currentIndex() == 2) {
		// "Default" here is the choice to follow the build.
		m_engine->set_global_default(f, s);
		// What every site's "Default" resolves to has just moved.
		refresh_default_labels();
	} else {
		// Belt and braces against the case above: a site rule with no site is
		// not a rule, and storing one is worse than refusing it because it
		// persists and matches nothing.
		const QString pattern = current_pattern();
		if (pattern.isEmpty())
			return;
		m_engine->set_setting(pattern, f, s);
	}
	emit policy_changed();
}
