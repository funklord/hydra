#include "ai.h"
#include "ai_providers.h"

#include "claude_provider.h"
#include "model_check.h"
#include "model_picker_dialog.h"
#include "ollama_provider.h"
#include "settings_dialog.h"
#include "settings_ui.h"

#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

using namespace settings_ui;

// The AI backends (Kconfig AI): the two providers, which one a setting
// chooses, and the settings page, moved here from the window and the
// dialog whole.

// What is saved for a provider, read into it. The API key is deliberately
// absent: the settings file is plain INI, and claude_provider holds the key
// in memory only, so it comes from the environment or is typed for one
// session.
void ai_load_settings(ollama_provider *local, claude_provider *external) {
	QSettings s = settings_store::settings_file();
	if (local) {
		local->set_endpoint(QUrl(s.value("ai/ollama_endpoint",
		                                  "http://localhost:11434").toString()));
		local->set_model(s.value("ai/ollama_model", "llama3").toString());
		local->set_model_chosen(s.contains("ai/ollama_model"));
		local->set_probe_timeout(s.value("ai/probe_timeout_ms", 2500).toInt());
	}
	if (external) {
		const QString model = s.value("ai/claude_model").toString();
		if (!model.isEmpty())
			external->set_model(model);
	}
}

void ai_save_settings(ollama_provider *local, claude_provider *external) {
	QSettings s = settings_store::settings_file();
	if (local) {
		settings_store::store_choice(s, "ai/ollama_endpoint", local->endpoint().toString(),
		                             QStringLiteral("http://localhost:11434"));
		settings_store::store_choice(s, "ai/ollama_model", local->model(),
		                             QStringLiteral("llama3"));
		settings_store::store_choice(s, "ai/probe_timeout_ms", local->probe_timeout(), 2500);
	}
	if (external) {
		claude_provider fresh;
		settings_store::store_choice(s, "ai/claude_model", external->model(), fresh.model());
	}
	s.sync();
}

ai_providers *ai_attach(QObject *owner) {
	auto *ai = new ai_providers;
	ai->local    = new ollama_provider(owner);
	ai->external = new claude_provider(owner);
	ai_load_settings(ai->local, ai->external);
	qInfo("ai: providers made (Ollama at %s, Claude %s)",
	      qPrintable(ai->local->endpoint().toString()),
	      ai->external->available() ? "with a key" : "without a key");
	// The struct goes with its owner; the providers are its children already.
	QObject::connect(owner, &QObject::destroyed, [ai] { delete ai; });
	return ai;
}

static ai_provider *choose(ai_providers *ai, ai_choice mode, QString *why) {
	if (!ai) {
		if (why)
			*why = "No AI providers were made to choose from.";
		return nullptr;
	}
	// Re-probe every time rather than trusting a cached answer. Ollama is
	// started and stopped like any other local service, so a result from
	// earlier in the session says nothing about now -- and the old code probed
	// asynchronously then read the answer immediately, which meant the first
	// use of the day *never* saw a running local model and quietly used the
	// external one instead.
	// The load knob reaches every AI tool, not only the investigation that
	// carries the slider: it is a statement about this machine.
	ai->local->set_load(settings_store::ai_load());
	ai->external->set_load(settings_store::ai_load());

	QApplication::setOverrideCursor(Qt::WaitCursor);
	const bool local_ok = ai->local->probe_now();
	QApplication::restoreOverrideCursor();
	const bool ext_ok   = ai->external->available();

	switch (mode) {
		case ai_choice::local_only:
			// Deliberately does *not* fall back. The whole value of this
			// setting is that "nothing leaves this machine" keeps meaning that
			// on the day the local model is not running (sec 1, sec 9.1).
			if (local_ok)
				return ai->local;
			if (why)
				*why = "No local model is answering, and the AI backend is set "
				       "to local only. Start Ollama or the server set in Settings, or change it there.";
			return nullptr;

		case ai_choice::external:
			if (ext_ok)
				return ai->external;
			if (why)
				*why = "Claude is selected but has no API key. Set one in "
				       "Settings, or ANTHROPIC_API_KEY.";
			return nullptr;

		case ai_choice::automatic:
			break;
	}

	// Local-first: a reachable local model handles everything and nothing
	// leaves the machine; the external one is the fallback, still gated behind
	// review-before-send by the dialogs.
	if (local_ok)
		return ai->local;
	if (ext_ok)
		return ai->external;
	if (why)
		*why = "No AI provider: start Ollama locally, or set ANTHROPIC_API_KEY.";
	return nullptr;
}

ai_provider *ai_choose(ai_providers *ai, ai_choice mode, QString *why) {
	QString reason;
	ai_provider *chosen = choose(ai, mode, &reason);
	static const char *const modes[] = { "automatic", "local only", "external" };
	if (chosen)
		qDebug("ai: %s chosen (setting: %s)", qPrintable(chosen->name()), modes[int(mode)]);
	else
		qInfo("ai: no provider (setting: %s): %s", modes[int(mode)], qPrintable(reason));
	if (why)
		*why = reason;
	return chosen;
}

ai_provider *ai_own(ai_providers *ai, ai_provider *chosen, QObject *owner) {
	if (!ai || !chosen)
		return nullptr;
	ai_provider *copy = nullptr;
	if (chosen == ai->local) {
		auto *local = new ollama_provider(owner);
		ai_load_settings(local, nullptr);
		// Probed itself, since readiness is per instance; chosen was just
		// found answering, so this is the same quick question again.
		local->probe_now();
		copy = local;
	} else if (chosen == ai->external) {
		auto *external = new claude_provider(owner);
		ai_load_settings(nullptr, external);
		copy = external;
	} else {
		return chosen;   // a backend this does not know how to copy
	}
	copy->set_load(settings_store::ai_load());
	return copy;
}

ai_provider *ai_routine(ai_providers *ai, QObject *owner, QString *why) {
	ai_provider *own = ai_own(ai, ai_choose(ai, settings_store::routine_ai_mode(), why), owner);
	// The routine model, where one is named, on the copy alone: the main
	// local model stays what the larger jobs asked for.
	if (auto *local = qobject_cast<ollama_provider *>(own)) {
		const QString model = settings_store::routine_ollama_model();
		if (!model.isEmpty()) {
			local->set_model(model);
			local->set_model_chosen(true);
		}
	}
	return own;
}

bool ai_is_shared(const ai_providers *ai, const ai_provider *provider) {
	return ai && provider && (provider == ai->local || provider == ai->external);
}

void ai_set_load(ai_providers *ai, int percent) {
	if (!ai)
		return;
	ai->local->set_load(percent);
	ai->external->set_load(percent);
}

void ai_routine_local(QObject *owner, std::function<void(ai_provider *)> ready) {
	auto *local = new ollama_provider(owner);
	ai_load_settings(local, nullptr);
	const QString model = settings_store::routine_ollama_model();
	if (!model.isEmpty()) {
		local->set_model(model);
		local->set_model_chosen(true);
	}
	local->set_load(settings_store::ai_load());
	QObject::connect(local, &ollama_provider::probe_finished, owner,
	                 [local, ready](bool) { ready(local); });
	local->probe();
}

QString ai_model_id(const ai_provider *provider) {
	if (const auto *o = qobject_cast<const ollama_provider *>(provider))
		return (o->is_ollama() ? "Ollama " : "Local ") + o->model();
	return provider ? provider->name() : QString();
}

bool ai_model_check_passes(const ai_provider *provider, QString *why) {
	// **No taint accepted by default** (holder, 2026-12-05, #model-check):
	// a local model reads the feed only once it has passed Hydra's check
	// for the parties the person counts.
	if (const auto *local = qobject_cast<const ollama_provider *>(provider))
		return model_check_passes(local->model(), why);
	return true;
}

namespace {

// Settings > AI: which backend, the local model and the routine one, Claude.
class ai_page : public QWidget {
	Q_DECLARE_TR_FUNCTIONS(ai_page)
public:
	explicit ai_page(ai_providers *ai);
	QLabel *status() const { return m_ai_status; }
	void load();
	void apply();
	void defaults();

private:
	void check_local_model();
	void update_ai_state();

	ollama_provider *m_local_ai = nullptr;
	claude_provider *m_external_ai = nullptr;
	QRadioButton *m_ai_auto     = nullptr;
	// The "Local only" description, kept because the Ollama endpoint field
	// below it can make that description false. See `update_ai_state`.
	QLabel       *m_ai_local_note = nullptr;
	QRadioButton *m_ai_local    = nullptr;
	QRadioButton *m_ai_external = nullptr;
	QLineEdit    *m_ollama_url   = nullptr;
	QLineEdit    *m_ollama_model = nullptr;
	QComboBox    *m_routine_ai   = nullptr;
	QLineEdit    *m_routine_model = nullptr;
	QSpinBox     *m_probe_timeout = nullptr;
	QPushButton  *m_check_local   = nullptr;
	// Nothing is claimed about the local model until it has been checked.
	enum class probe_state { unknown, checking, reachable, unreachable };
	probe_state   m_probe_state = probe_state::unknown;
	QLineEdit    *m_claude_model = nullptr;
	QLineEdit    *m_claude_key   = nullptr;
	QLabel       *m_ai_status    = nullptr;
};

ai_page::ai_page(ai_providers *ai)
    : m_local_ai(ai ? ai->local : nullptr), m_external_ai(ai ? ai->external : nullptr) {
	setObjectName("page_ai");
	QWidget *page = this;
	auto *v = new QVBoxLayout(page);

	auto *intro = new QLabel(
	  tr("The tree reorganizer and the ad-filter proposals ask a model. Only "
	  "metadata is ever sent — titles, URLs and structure — and nothing "
	  "leaves until you review it and press Send."), page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	v->addWidget(section_heading(tr("Which backend"), page));

	// A radio group stays a radio group: three mutually exclusive answers to
	// one question, which is exactly what radios are for.
	auto *group = new QWidget(page);
	auto *gv    = new QVBoxLayout(group);
	gv->setContentsMargins(0, 0, 0, 0);

	// **A short label with the explanation under it, which is what every other
	// setting on these pages does.** These three carried their qualifier in the
	// label -- "Automatic -- use the local model when it is running" -- and a
	// QRadioButton does not wrap, so that one line held this page at 309 pixels
	// and would not give any of it back.
	//
	// The explanations were tooltips, and a tooltip needs a pointer to hover.
	// On the Android build there is none, so the reasoning behind the one
	// setting on these pages that decides whether anything leaves the machine
	// was reachable on a desktop and invisible on a phone. Putting it under the
	// button costs three lines and is legible everywhere.
	m_ai_auto     = new QRadioButton(tr("Automatic"), group);
	m_ai_local    = new QRadioButton(tr("Local only"), group);
	m_ai_external = new QRadioButton(tr("Claude"), group);

	// The point of the middle one: sec 1's "data stays on the machine" should be
	// something you can hold the app to, not a default that silently lapses the
	// first time Ollama is not running.
	const QString why[] = {
		tr("Uses the local model when it is running, and falls back to Claude "
		   "only when none answers."),
		tr("Never uses an external service. If the local model is not running "
		   "the AI features are simply unavailable, rather than quietly "
		   "switching."),
		tr("An external service. Everything sent is reviewed first, on every "
		   "feature that sends anything."),
	};
	int which = 0;
	for (QRadioButton *b : { m_ai_auto, m_ai_local, m_ai_external }) {
		gv->addWidget(b);
		QLabel *note = dim_label(why[which], group);
		// Indented under its button rather than against the margin, so it reads
		// as belonging to the one above it and not to the one below.
		note->setContentsMargins(22, 0, 0, 6);
		gv->addWidget(note);
		// The middle one is the only claim on this page that a field further
		// down can falsify, so it is kept rather than written once.
		if (b == m_ai_local) {
			m_ai_local_note = note;
			// Named so a test can read the sentence a person reads, rather
			// than the field it is derived from.
			note->setObjectName("ai_local_note");
		}
		connect(b, &QRadioButton::toggled, this, &ai_page::update_ai_state);
		++which;
	}
	v->addWidget(group);

	v->addWidget(section_heading(tr("Routine tasks"), page));
	m_routine_ai = new QComboBox(page);
	m_routine_ai->setObjectName("routine_ai");
	m_routine_ai->addItem(tr("Local only"), int(ai_choice::local_only));
	m_routine_ai->addItem(tr("Automatic"), int(ai_choice::automatic));
	m_routine_ai->addItem(tr("Claude"), int(ai_choice::external));
	v->addWidget(settings_row(
	  tr("Backend"),
	  tr("For small jobs that run often, such as reading what a video is each "
	  "time Find Media looks one up. Separate from the choice above, so "
	  "those can stay on this machine whatever the larger jobs use."),
	  m_routine_ai, page));
	m_routine_model = new QLineEdit(page);
	m_routine_model->setObjectName("routine_model");
	m_routine_model->setPlaceholderText(tr("the local model below"));
	v->addWidget(settings_row(
	  tr("Local model"),
	  tr("A smaller, faster model is usually enough for these."),
	  m_routine_model, page, /*wide=*/true));
	// The paragraph that used to sit here said what "Local only" means, which
	// is now written under the button it is about. Two statements of one fact,
	// four lines apart, read as two facts and send the reader back to compare
	// them.

	v->addWidget(section_heading(tr("Local model"), page));
	m_ollama_url = new QLineEdit(page);
	m_ollama_url->setObjectName("ollama_url");
	m_ollama_url->setPlaceholderText("http://localhost:11434");
	// **"Local only" is a promise this field can break**, and the two are four
	// lines apart on one page. Rechecked as it is typed, so the description
	// above describes what is in the box rather than what was in it when the
	// dialog opened.
	connect(m_ollama_url, &QLineEdit::textChanged, this,
	         &ai_page::update_ai_state);
	v->addWidget(settings_row(tr("Endpoint"), tr("Where Ollama is listening, or llama.cpp's server, or another with OpenAI's API."),
	                           m_ollama_url, page, /*wide=*/true));
	m_ollama_model = new QLineEdit(page);
	m_ollama_model->setObjectName("ollama_model");
	m_ollama_model->setPlaceholderText("llama3");
	// **Chosen from a list that says who made each and whether its training
	// data is published, downloaded when asked, and checked** (#model-check).
	auto *model_box = new QWidget(page);
	auto *model_row = new QHBoxLayout(model_box);
	model_row->setContentsMargins(0, 0, 0, 0);
	model_row->addWidget(m_ollama_model, 1);
	auto *choose = new QPushButton(tr("C&hoose…"), model_box);
	choose->setObjectName("choose_model");
	model_row->addWidget(choose);
	connect(choose, &QPushButton::clicked, this, [this] {
		const QString url = m_ollama_url->text().trimmed();
		model_picker_dialog d(QUrl(url.isEmpty() ? QStringLiteral("http://localhost:11434") : url),
		                      m_ollama_model->text().trimmed().isEmpty() ? QStringLiteral("llama3")
		                                                                 : m_ollama_model->text().trimmed(),
		                      this);
		if (d.exec() == QDialog::Accepted && !d.chosen().isEmpty())
			m_ollama_model->setText(d.chosen());
	});
	v->addWidget(settings_row(tr("Model"), tr("Which model to ask for. Choose shows who made each, "
	                           "downloads one when asked, and checks what it will and will not say."),
	                           model_box, page, /*wide=*/true));

	m_probe_timeout = new QSpinBox(page);
	m_probe_timeout->setRange(100, 15000);
	m_probe_timeout->setSingleStep(250);
	m_probe_timeout->setSuffix(tr(" ms"));
	// Why anyone would touch this: the cost is only paid when the endpoint
	// stops being local, and then it is paid every time.
	v->addWidget(settings_row(
	  tr("Reachability timeout"),
	  tr("Rechecked whenever a backend is needed, since Ollama is started and "
	  "stopped like any service. Loopback answers in about a millisecond; a "
	  "remote host that drops packets never answers at all and costs this "
	  "whole timeout each time — so lower it if the endpoint is not on this "
	  "machine."),
	  m_probe_timeout, page));

	m_check_local = new QPushButton(tr("&Check now"), page);
	m_check_local->setObjectName("check_local");
	connect(m_check_local, &QPushButton::clicked, this,
	         &ai_page::check_local_model);
	v->addWidget(settings_row(tr("Check the local model"),
	                           tr("Ask the endpoint above whether it is there."),
	                           m_check_local, page));

	v->addWidget(section_heading(tr("Claude"), page));
	m_claude_model = new QLineEdit(page);
	m_claude_model->setObjectName("claude_model");
	m_claude_model->setPlaceholderText("claude-opus-5");
	v->addWidget(settings_row(tr("Model"), tr("Which Claude model to send to."),
	                           m_claude_model, page, /*wide=*/true));

	m_claude_key = new QLineEdit(page);
	m_claude_key->setEchoMode(QLineEdit::Password);
	m_claude_key->setPlaceholderText(tr("from ANTHROPIC_API_KEY"));
	// Not persisted, and it says so rather than letting someone find out. The
	// settings file is plain INI and an API key does not belong in one; the
	// same reasoning that keeps it out of the tree and policy files applies
	// here, and writing it anywhere readable would be security theatre.
	v->addWidget(settings_row(
	  tr("API key"),
	  tr("Not saved — kept in memory for this session only. Set "
	  "ANTHROPIC_API_KEY in your environment for it to persist; this settings "
	  "file is plain text and a credential does not belong in one."),
	  m_claude_key, page, /*wide=*/true));

	// Created here but *not* added to this layout: the constructor pins it
	// below the scroll area so it is always visible.
	m_ai_status = new QLabel;
	m_ai_status->setObjectName("ai_status");
	m_ai_status->setWordWrap(true);
	m_ai_status->setContentsMargins(6, 4, 6, 4);
	v->addStretch(1);

	// Opening a settings window must not reach out to the network by itself:
	// the endpoint may be remote, may be wrong, and may be mid-edit. The probe
	// is a button, and until it is pressed nothing is claimed either way.
	if (m_local_ai) {
		connect(m_local_ai, &ollama_provider::probe_finished, this,
		         [this](bool reachable) {
			m_probe_state = reachable ? probe_state::reachable
			                          : probe_state::unreachable;
			m_check_local->setEnabled(true);
			update_ai_state();
		});
	}
	load();
}

void ai_page::check_local_model() {
	if (!m_local_ai || m_probe_state == probe_state::checking)
		return;
	m_probe_state = probe_state::checking;
	m_check_local->setEnabled(false);
	// Apply what is currently in the fields first, or the button would test
	// the old endpoint while showing the new one.
	const QString url = m_ollama_url->text().trimmed();
	m_local_ai->set_endpoint(QUrl(url.isEmpty() ? "http://localhost:11434" : url));
	m_local_ai->set_probe_timeout(m_probe_timeout->value());
	update_ai_state();
	m_local_ai->probe();          // asynchronous: the window stays usable
}

void ai_page::update_ai_state() {
	if (!m_ai_status)
		return;

	// **The endpoint decides what "Local only" is able to promise.** It said
	// "Never uses an external service" unconditionally, while the field below
	// it takes any URL -- so pointing Ollama at a box on the LAN left the page
	// stating the opposite of what it would then do. Read from the field and
	// not from the saved value: the person changing it is looking at it now.
	if (m_ai_local_note && m_ollama_url) {
		const QString typed = m_ollama_url->text().trimmed();
		const QUrl endpoint(typed.isEmpty() ? m_ollama_url->placeholderText()
		                                     : typed);
		m_ai_local_note->setText(
		  ollama_provider::endpoint_is_local(endpoint)
		    ? tr("Never uses an external service. If the local "
		         "model is not running the AI features are simply "
		         "unavailable, rather than quietly switching.")
		    : tr("Never uses Claude — but the endpoint below is %1, "
		         "which is not this machine, so what is sent still "
		         "leaves it. If it does not answer the AI features are "
		         "simply unavailable, rather than quietly switching.")
		          .arg(endpoint.host().isEmpty() ? typed : endpoint.host()));
	}

	const bool ext_ok = m_external_ai &&
	                     (m_external_ai->has_api_key() ||
	                      !m_claude_key->text().trimmed().isEmpty());

	// Report only what has been established. Before the button is pressed the
	// honest answer is "not checked", not "unavailable" -- the latter would be
	// a claim about the user's machine that nothing here has verified.
	if (m_probe_state == probe_state::checking) {
		m_ai_status->setText(tr("Checking the local model…"));
		return;
	}

	QString msg;
	if (m_ai_external->isChecked() && !ext_ok) {
		msg = tr("<b>No API key.</b> Set one above for this session, or "
		      "<tt>ANTHROPIC_API_KEY</tt> in your environment.");
	} else if (m_probe_state == probe_state::unknown) {
		msg = m_ai_local->isChecked() || m_ai_auto->isChecked()
		          ? tr("Local model not checked yet — press <b>Check now</b> to see "
		            "whether it is running.")
		          : QString();
	} else if (m_probe_state == probe_state::reachable) {
		msg = m_ai_external->isChecked()
		          ? tr("Local model is reachable, but Claude is selected — requests "
		            "will leave this machine.")
		          : tr("Local model is reachable — nothing will leave this machine.");
	} else {   // unreachable
		if (m_ai_local->isChecked())
			msg = tr("<b>The local model did not answer.</b> With <i>Local only</i> "
			      "set, the reorganizer and filter proposals stay unavailable "
			      "rather than falling back — which is what that setting is for.");
		else if (m_ai_auto->isChecked())
			msg = ext_ok ? tr("<b>The local model did not answer</b>, so Claude "
			                "would be used — with review before anything is sent.")
			             : tr("<b>Neither backend is available.</b> Start Ollama, or "
			                "set an API key.");
	}
	m_ai_status->setText(msg);
}

void ai_page::load() {
	if (m_local_ai) {
		put_value(m_ollama_url, m_local_ai->endpoint().toString());
		put_value(m_ollama_model, m_local_ai->model());
		m_probe_timeout->setValue(m_local_ai->probe_timeout());
	}
	if (m_external_ai)
		put_value(m_claude_model, m_external_ai->model());
	if (m_routine_ai) {
		m_routine_ai->setCurrentIndex(
		  m_routine_ai->findData(int(settings_store::routine_ai_mode())));
		put_value(m_routine_model, settings_store::routine_ollama_model());
	}
	switch (settings_store::ai_mode()) {
		case ai_choice::local_only: m_ai_local->setChecked(true); break;
		case ai_choice::external:   m_ai_external->setChecked(true); break;
		case ai_choice::automatic:  m_ai_auto->setChecked(true); break;
	}
	update_ai_state();
}

void ai_page::apply() {
	if (m_local_ai) {
		const QString url = m_ollama_url->text().trimmed();
		m_local_ai->set_endpoint(QUrl(url.isEmpty() ? "http://localhost:11434"
		                                            : url));
		const QString model = m_ollama_model->text().trimmed();
		// An empty field follows the default, which resolves to a model
		// Ollama has (ollama_provider::default_among).
		m_local_ai->set_model(model.isEmpty() ? QStringLiteral("llama3") : model);
		m_local_ai->set_model_chosen(!model.isEmpty());
		m_local_ai->set_probe_timeout(m_probe_timeout->value());
		// No probe here. Pressing OK is not a request to contact anything, and
		// whatever needs a backend re-probes when it needs one anyway.
	}
	if (m_external_ai) {
		const QString model = m_claude_model->text().trimmed();
		if (!model.isEmpty())
			m_external_ai->set_model(model);
		const QString key = m_claude_key->text().trimmed();
		if (!key.isEmpty())
			m_external_ai->set_api_key(key);   // memory only, never stored
	}
	settings_store::set_ai_mode(m_ai_local->isChecked()    ? ai_choice::local_only
	                            : m_ai_external->isChecked() ? ai_choice::external
	                                                         : ai_choice::automatic);
	if (m_routine_ai) {
		settings_store::set_routine_ai_mode(
		  static_cast<ai_choice>(m_routine_ai->currentData().toInt()));
		settings_store::set_routine_ollama_model(m_routine_model->text());
	}
	ai_save_settings(m_local_ai, m_external_ai);
}

void ai_page::defaults() {
	ollama_provider fresh_local;
	claude_provider fresh_remote;
	put_value(m_ollama_url, fresh_local.endpoint().toString());
	put_value(m_ollama_model, fresh_local.model());
	m_probe_timeout->setValue(fresh_local.probe_timeout());
	put_value(m_claude_model, fresh_remote.model());
	m_ai_auto->setChecked(true);
	m_routine_ai->setCurrentIndex(m_routine_ai->findData(int(ai_choice::local_only)));
	m_routine_model->clear();
	// The API key is not touched: it was never stored, so it has no default
	// to go back to, and clearing it would throw away something the user
	// typed this session for no gain.
	update_ai_state();
}

}  // namespace

QWidget *ai_settings_page(ai_providers *ai, QWidget **status) {
	auto *page = new ai_page(ai);
	*status = page->status();
	return page;
}

void ai_settings_apply(QWidget *page) {
	if (auto *p = dynamic_cast<ai_page *>(page))
		p->apply();
}

void ai_settings_defaults(QWidget *page) {
	if (auto *p = dynamic_cast<ai_page *>(page))
		p->defaults();
}
