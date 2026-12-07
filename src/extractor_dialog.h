#pragma once

#include "site_extractor.h"

#include <QDialog>
#include <QPointer>
#include <QHash>

#include <memory>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class ai_provider;
class extractor_signals;
class extractor_store;
class stream_probe;
class helper_host;
struct helper_call;

// Ask for a parser for this site, then judge the answer (architecture doc
// sec 11.5).
//
// The third use of the same diff/accept shape as the tree reorganizer (sec 9) and
// the filter loop (sec 12): show exactly what will be sent, send nothing until
// asked, validate what comes back, and let the user accept or refuse. What
// differs is the output -- a script rather than a rearrangement or a rule -- and
// the gate, which here is that the script must pick a URL the page really
// requested.
class extractor_dialog : public QDialog {
	Q_OBJECT
public:
	extractor_dialog(extractor_signals *signals_source, extractor_store *store,
	                  ai_provider *provider, const QString &site_host,
	                  const QUrl &page_url, QWidget *parent = nullptr);

	// **Cancels whatever it asked for.** The provider outlives this dialog --
	// it belongs to the window -- and `ai_provider::finished` carries no
	// request identity, so a reply still in flight when this closes is
	// broadcast to whichever dialog is connected when it lands. That is a
	// different question's answer arriving as this one's.
	//
	// `reorganize_dialog` has always done this and these two never did.
	~extractor_dialog() override;

	// The evidence, folded down to something a person can read and a model can
	// use. A player requests hundreds of segments that differ only by a number,
	// and sending all of them buries the handful of requests that matter.
	// The rows only. **What the server said an address serves is deliberately
	// not here** -- it is printed as a legend below the table, by the caller.
	// This used to take a `served` map and annotate the rows with it; when the
	// note moved out, the parameter stayed and did nothing for a day, and a test
	// went on comparing the annotated and un-annotated forms for equality.
	// Removing it makes the property structural: there is no longer a way to ask
	// this function to put a served type in a row, so no arrow can appear in one
	// and no model can test a url for it.
	static QString summarise(const QList<evidence_request> &evidence,
	                          int *kept = nullptr);

	// Which addresses are worth asking the server about, most promising first.
	//
	// Not all of them: probing costs a request each, and most of a page's
	// traffic is furniture the gate would refuse anyway. Skips the page itself
	// and anything fetched as a script or an image, keeps one per repeated
	// shape, and puts the addresses fetched *once* first -- a manifest is
	// fetched once and its segments are not, so that ordering spends the budget
	// where the answer usually is.
	static QList<evidence_request> candidates(const QList<evidence_request> &evidence,
	                                           const QUrl &page, int max);

	// Enough to cover a manifest and a representative segment or two without
	// turning a review into a crawl.
	static constexpr int k_max_probes = 10;

	// Models fence code even when asked not to. Strip it rather than fail.
	static QString strip_fences(const QString &reply);

	// What the script did, rendered for a person (sec 11.5.1). Pure, so the
	// wording is tested without standing up a dialog -- and the wording is the
	// point, since this is what consent is given against.
	static QString transcript_text(const QList<helper_call> &calls);

	// Run proposals with the helper tier. Null, the default, is the pure tier:
	// the script gets no `hydra` and there is nothing to show.
	//
	// **Call it either way.** The shell passes null when `extractor_fetch` is
	// blocked for the site, which is the default -- and that is the state worth
	// saying out loud, because the script then cannot open a manifest and the
	// failure arrives as "no stream found" with the reason invisible. Passing
	// null explicitly is what lets this set the note; leaving it uncalled looks
	// the same from in here and says nothing.
	//
	// **`keep` owns what `helpers` stands on**, and a judgement holds it until
	// it ends. A judgement runs on its own thread, and closing the dialog does
	// not stop it: exec() returns, the caller's helper host, allowlist and
	// fetcher went out of scope, and a script still inside a fetch -- up to
	// the budget's ten-second deadline -- carried on into freed memory. Held
	// here, they are released on this thread once the last judgement is done.
	void use_helpers(helper_host *helpers, std::shared_ptr<void> keep = {});

private:
	void build_ui();
	void on_send();
	void on_reply(const QString &text);
	void on_judged(const extractor_verdict &verdict);
	void on_failed(const QString &error);
	void on_accept();

	// The sec 10 content-type tier: fetch what was picked, with the page's own
	// context, and say what it really serves. Advisory unless it contradicts.
	void confirm_by_fetching();
	void show_transcript();

	// Ask the server about the likely candidates before the model is asked
	// anything, and fold the answers into the payload.
	void probe_candidates();
	void offer_from_manifest();
	void rebuild_payload();

	extractor_signals *m_signals  = nullptr;
	extractor_store   *m_store    = nullptr;
	ai_provider       *m_provider = nullptr;
	stream_probe      *m_probe    = nullptr;
	helper_host       *m_helpers  = nullptr;
	std::shared_ptr<void> m_helpers_keep;
	QString            m_site;
	// What the last refused attempt was, and why. Fed back into the next
	// payload: the gate's refusals name exactly what to change, and until now
	// none of them reached the model -- "you can send again" sent the identical
	// prompt, so a second attempt had no more to go on than the first.
	QString            m_last_refused_source;
	QString            m_last_refused_reason;
	QUrl               m_page;
	QList<evidence_request> m_evidence;
	QString            m_proposal;
	bool               m_written_here = false;   // not a model's: see offer_from_manifest
	int                m_judging = 0;            // which proposal the verdict is for
	QHash<QString, QString> m_served;   // url -> what it actually returned
	// The same answers, kept as the gate needs them rather than as the payload
	// prints them: the addresses the tier positively identified as a playlist.
	// Parsing them back out of the human sentence above would be a second
	// spelling of one fact, and the two would drift.
	QSet<QString>           m_manifests;
	int                m_pending = 0;   // probes still out
	extractor_verdict  m_verdict;

	QStackedWidget *m_pages   = nullptr;
	QPlainTextEdit *m_payload = nullptr;
	QPlainTextEdit *m_script  = nullptr;
	// **Where the payload is going, in a label nothing else writes to.**
	//
	// This used to be `m_status`'s first text, and `m_status` is also the
	// working line -- "Asking...", a probe result, a failure. The extractor
	// probes its candidates the moment it opens, so by the time anybody read
	// the screen the sentence naming the provider had been replaced by a
	// count of addresses, on the one dialog whose payload is every address
	// the page requested. A sentence that has to be read before pressing Send
	// cannot share a widget with progress.
	QLabel         *m_provider_note = nullptr;
	// **What the script will be allowed to do**, set by `use_helpers` and shown
	// only when the answer is "nothing". Its own label for the reason the one
	// above records: a sentence that has to be read before pressing Send cannot
	// share a widget with the status line, which gets rewritten.
	QLabel         *m_tier_note = nullptr;
	// **The status line, which takes no room when it has nothing to say.**
	//
	// Splitting the provider sentence into its own label left this one empty
	// on a freshly opened dialog, and an empty `QLabel` still reserves a line:
	// a blank strip appeared above the payload in all three. Going through one
	// method rather than calling `setText` in a dozen places is what makes the
	// rule -- empty means hidden -- a property of the widget instead of
	// something every caller has to remember.
	void say(const QString &text);
	QLabel         *m_status  = nullptr;
	QLabel         *m_result  = nullptr;
	QPlainTextEdit *m_transcript = nullptr;
	QLabel         *m_transcript_label = nullptr;
	QPushButton    *m_send    = nullptr;
	QPushButton    *m_apply   = nullptr;
};
