#pragma once

#include "request_filter.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QUrl>

#include <atomic>

// Passive signal collection for the filter-evolution loop (architecture doc
// sec 12.1): the second interceptor consumer. It logs requests that slipped
// through and match ad-shaped heuristics -- third-party, ad-serving URL shapes,
// high-frequency beacons -- so the AI has real evidence to propose against and
// the dry-run has real URLs to simulate on.
//
// sec 12.1's *user-driven* half -- the "zap this" element picker that captures a
// leaked ad's selector and DOM snippet -- is not here. It needs script
// injection and a QWebChannel bridge into the page, which is plumbing that
// arrives with the password manager in step 7 (sec 13.2). Until then the loop runs
// on passive evidence only, which is enough for network rules but not for
// cosmetic ones.
//
// Thread note: fed from the interceptor thread, read from the UI thread.
class filter_signals : public QObject, public request_observer {
	Q_OBJECT
public:
	explicit filter_signals(QObject *parent = nullptr);

	void on_request(const request_context &ctx, const request_decision &d) override;

	// Requests that got through and look ad-shaped, for this page.
	QStringList suspects_for(const QString &site_host) const;
	// **Requests this browser refused on the page**, by address without its
	// query. A request a page expects to succeed and sees fail is the oldest
	// way a page notices an ad blocker, and nothing on the page side shows
	// it; the YouTube wall of 2026-10-25 could not be told apart from a
	// detection of this kind without it. Bounded like the rest.
	QStringList refused_for(const QString &site_host) const;
	// How many of those there are. **Suspects, not everything observed** --
	// this sat directly under `observed_for` and was read as its count by the
	// next caller to arrive, who then showed "N requests seen, M ad-shaped"
	// with N and M always equal. Moved up beside the list it actually counts.
	int count_for(const QString &site_host) const;

	// **How many requests were stopped on this page** (project.md
	// #blocked-count): each one, however often the same address is asked for,
	// stand-ins among them. By page, where the lists above are by site, as
	// this is what is said about the one being looked at. `begin_page` is
	// told as a page starts to load, with the address it is leaving or
	// loading again.
	int  stopped_on(const QUrl &page) const;
	void begin_page(const QUrl &page);
	// The count was shown; the next one stopped is said.
	void heard() { m_said.store(false); }

signals:
	// Something was stopped since `heard`. Once, however many: a page can
	// have hundreds refused in a second.
	void stopped();

public:

	// Everything seen on this page -- the corpus a rule is simulated against.
	QStringList observed_for(const QString &site_host) const;
	// Every site anything was observed on this session: the pages somebody
	// used, which is the known-clean set a proposed rule is dry-run against
	// before it is offered (sec 12's regression feedback).
	QStringList sites() const;

	// **A capability a page asked for, and what it was told.**
	//
	// The second kind of passive signal, and it is here rather than in a log of
	// its own for the reason this class exists at all: evidence a page generated
	// belongs where the rest of the evidence about that page is, so a report
	// filed later can carry it without capturing anything new at the moment the
	// button is pressed.
	//
	// It earns its place on a case this project could not answer from inside
	// itself. Teams asks for a camera on a phone, is granted one by the shield
	// and by Android, and still tells the person it has none -- and the only way
	// to see any of that was a debug switch on the desktop and a logcat line on
	// the handset. Neither is reachable by somebody using the browser, which is
	// precisely who is looking at the page when it happens.
	//
	// `answer` is what *this browser* said: allowed, blocked, or asked. What the
	// page then did with it is not knowable from here, and that gap is the point
	// -- a request granted and a page still complaining is a different fault
	// from a request refused, and the two were indistinguishable before this.
	void note_capability(const QString &site_host, const QString &feature,
	                      const QString &origin, const QString &answer);
	// Most recent first, because a page that asks in a loop should not push the
	// interesting first attempt off the end of what a person is shown.
	QStringList capabilities_for(const QString &site_host) const;

	// **What the page patches did**, one line per frame report, from the
	// injected script's own account of itself (`scriptlets::describe`). A
	// rule that was in force and changed nothing looks, from every other
	// signal here, exactly like a rule that does not exist; this is the one
	// that tells them apart. Most recent first and bounded, like the
	// capabilities.
	void note_scriptlets(const QString &site_host, const QString &line);
	QStringList scriptlets_for(const QString &site_host) const;

	// **What the page showed when somebody last complained about it**
	// (`ad_probe`). Replaced rather than appended: it is a snapshot of one
	// moment, and the filter dialog wants the latest, not a history.
	void note_detected(const QString &site_host, const QStringList &lines);
	QStringList detected_for(const QString &site_host) const;

	void clear_site(const QString &site_host);
	// Forget every site at once, for "Clear browsing data".
	//
	// **This is a browsing record and it was not being cleared.** The shell's
	// clear dropped cookies, the cache, session permission answers and the
	// proxy's publications, and left this behind for the life of the process
	// -- which is the moment a person has just said they want the browser to
	// forget where they have been.
	//
	// Returns how many sites were dropped, so the caller can say what it did
	// rather than claiming a clear it cannot see the size of.
	int clear_all();


	// Heuristics only, deliberately loose: this decides what to *show a human*,
	// not what to block.
	static bool looks_ad_shaped(const QString &url, const QString &request_host,
	                             const QString &site_host);

private:
	mutable QMutex m_lock;
	QHash<QString, int> m_stopped;         // by page, without its fragment
	std::atomic<bool>   m_said{ false };
	QHash<QString, QStringList> m_suspects;
	QHash<QString, QStringList> m_refused;
	QHash<QString, QStringList> m_observed;
	// Bounded, like the two above: a page that asks for a camera every second
	// must not turn a diagnostic into a leak of memory.
	QHash<QString, QStringList> m_capabilities;
	QHash<QString, QStringList> m_scriptlets;
	QHash<QString, QStringList> m_detected;
};
