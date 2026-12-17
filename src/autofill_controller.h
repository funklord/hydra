#pragma once

#include "keepass_protocol.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <functional>

class keepass_bridge;
class policy_engine;
class vault;

// The object injected pages talk to (architecture doc sec 13.2), and the gate
// between an untrusted page and the vault.
//
// Everything a page can reach goes through here, so this is where sec 13.3's
// rules are enforced rather than trusted to the content script:
//
//  * The page does not choose the origin it is asking about. The shell sets it
//    from the real URL of the view, and a request naming anything else is
//    refused -- otherwise a cross-origin iframe could ask for the top page's
//    credentials, or a lookalike could ask for the real site's.
//  * Autofill is a PolicyEngine feature, so the per-site tri-state and the
//    global default govern it exactly like JavaScript or cookies, and a
//    policy-blocked site is never filled.
//  * HTTPS-only fill is on by default; filling a password over plain HTTP puts
//    it on the wire.
//  * Nothing is auto-submitted, and credentials are held only for the fill
//    that asked for them.
class autofill_controller : public QObject {
	Q_OBJECT
public:
	// Brings the link to KeePassXC back, then runs the function given. False if
	// it will not try, and the request is refused as it always was.
	using link_helper = std::function<bool(std::function<void()>)>;
	void set_link_helper(link_helper fn) { m_link = std::move(fn); }

	autofill_controller(keepass_bridge *bridge, policy_engine *policy,
	                     QObject *parent = nullptr);

	// A KeePass file opened in Hydra (vault.h). While it is open it answers
	// first, and KeePassXC, where paired, for what it does not have.
	void set_vault(vault *v);

	// Called by the shell on navigation. The page never sets this.
	void set_page_origin(const QString &origin);
	QString page_origin() const { return m_origin; }

	// **The shipped answer, named once.** `restore_page_defaults` reads every
	// other page's defaults from a freshly built object rather than from a
	// second table of constants; this one is a constant on the class instead,
	// which is the same rule with one fewer object. Building an
	// `autofill_controller` to read a bool would need a bridge and a policy,
	// and it dragged the whole class into the link set of every binary that
	// touches the settings dialog -- `test_settings` failed to link on its
	// vtable, which is what said so.
	static constexpr bool k_https_only_default = true;

	// Both halves, because the settings page needs to read it back: a value
	// that can be written and not read cannot be shown in the control that
	// sets it.
	void set_https_only(bool on) { m_https_only = on; }
	bool https_only() const { return m_https_only; }

	// Why a fill would be refused right now; empty when it would proceed.
	QString blocked_reason(const QString &origin) const;

public slots:
	// --- Reachable from injected page scripts. Treat every argument as hostile.
	void request_credentials(const QString &origin);

	// **The first step of a multi-step sign-in** (sec 13.2): a page asking
	// who you are before it asks for a password. Gated exactly like a fill,
	// and answered with the login alone -- no password crosses to a page that
	// has nowhere to put one.
	void request_identifier(const QString &origin);

	// That first step was submitted with this login. Kept for the next page
	// on the same origin, for ten minutes, so step two fills from the right
	// entry and a save there names whose password it is. A page can only
	// name a login for its own origin, and what it names only chooses between
	// that site's own entries.
	void note_login(const QString &origin, const QString &login);

	// A login form was submitted. The page is *offering* -- nothing is stored
	// until a person says so, and the same origin gate applies: a page may
	// offer a credential for the site it is actually on and for nothing else.
	void offer_to_save(const QString &origin, const QString &login,
	                    const QString &password);

	// Ask KeePassXC for a password of its own devising. Reachable from the page
	// because a registration form is where one is wanted; it returns nothing to
	// the page except the password it generated, and stores nothing.
	void request_generated_password(const QString &origin);

public:
	// **Not slots, and that is the protection, not a style.** Everything
	// above is what the page's channel may call; these three answer a
	// person or a test. They sat under `slots` while their comments said no
	// page could reach them, which held only because the desktop channel
	// lives in an isolated world -- a backend whose channel is the page's own
	// would have let a page confirm its own save into the vault.

	// **The key was pressed**, where `request_credentials` is the page asking.
	// A login kept for a host this one is under is filled only for this: the
	// page may be somebody else's, and by itself it would only have to load.
	void fill_for_person();

	// The shell's answer to `save_offered`: store it, or do not. Called from the
	// prompt, never from a page.
	void confirm_save(bool yes);

	// The shell's answer to `choice_needed`: which of the offered entries to
	// fill, by index, or a negative number to fill nothing. Called from the
	// picker, never from a page.
	void choose(int index);

	// Hand the controller a reply as if KeePassXC had sent one.
	//
	// A test seam, and named so nobody mistakes it for anything else. The
	// decision this class makes -- fill one, ask about several, say so about
	// none -- is worth checking without a paired vault, and the path that
	// normally reaches it needs a live bridge, a socket and a human confirming
	// a dialog. Not a slot, so no page can reach it; `try_keepass` covers the
	// same code arriving from a real KeePassXC.
	void offer_for_test(const QList<credential> &entries);

signals:
	// Delivered back to the page: a JSON array of {name, login, password}.
	// **At most one entry**, and only ever the one that is going to be filled.
	void credentials_ready(const QString &json);
	// A human-readable refusal, for the key's tooltip.
	void refused(const QString &reason);
	// A page asked. Emitted before the gate runs, so the shell learns this page
	// has a login form on it whether or not the fill is going to be allowed --
	// which is the difference between a key that appears only when things work
	// and a key that can tell you *why* they did not.
	void requested();
	// A credential was submitted that is worth offering to store. Carries the
	// login and the host to name in the prompt and **not** the password: the
	// prompt says "save the password for alice at bank.example", because a
	// prompt that displays it is a prompt that shoulder-surfs.
	// `where` is what it would be saved to.
	void save_offered(const QString &login, const QString &host, const QString &where);
	// A save was said yes to, and the file it is for has been locked
	// meanwhile. It is kept for ten minutes and saved once that is opened.
	void unlock_wanted();
	// What became of that.
	void save_finished(bool ok, const QString &message);
	// A password KeePassXC generated, on its way to the field that asked.
	void generated_password(const QString &password);
	// More than one entry matched, so a person has to say which. Carries the
	// names and logins **without the passwords**: the picker shows what is
	// needed to tell two accounts apart and no more, and the password is
	// still held here until `choose` says where it is going.
	void choice_needed(const QStringList &labels);

private:
	void on_logins(int tag, const QList<credential> &entries);
	void on_saved(int tag, bool ok, const QString &message);
	void store(const credential &c, const QString &origin);
	// The page's half of `blocked_reason`, and where a login would come from.
	QString page_reason(const QString &origin) const;
	QString source_reason() const;
	bool vault_open() const;
	bool bridge_ready() const;
	void deliver(const credential &c);

	keepass_bridge *m_bridge = nullptr;
	QPointer<vault> m_vault;
	// Which of the two the entries in `m_known` are in: their ids mean nothing
	// to the other.
	bool            m_known_in_vault = false;
	bool            m_by_person = false;
	int             m_person_tag = 0;
	bool            m_offer_to_vault = false;
	credential      m_unsaved;          // said yes to, and the file locked
	QString         m_unsaved_origin;
	qint64          m_unsaved_at = 0;
	link_helper     m_link;
	bool            m_linking = false;
	bool            m_asked_identifier = false;
	policy_engine  *m_policy = nullptr;
	QString m_origin;
	bool    m_https_only = k_https_only_default;
	// **Static, so tags are unique across the per-view controllers.** There
	// is one controller per view now, each connected to the one shared
	// keepass_bridge, so every reply reaches every controller and each keeps
	// only the one whose tag it holds. Per-instance counters would collide --
	// two views both waiting on tag 1 -- and a reply would be delivered to the
	// wrong view. A single monotonic source across the process removes that.
	static int s_next_tag;
	int     m_pending  = 0;
	// Separate tags per kind of request. One `m_pending` was enough while a
	// fill was the only thing in flight; a save confirmed while a generate is
	// outstanding would otherwise answer the wrong one.
	int     m_save_tag     = 0;
	int     m_generate_tag = 0;

	// Entries waiting on a person to choose between them. Held **here** rather
	// than handed to the page to sort out: the old arrangement sent every
	// matching credential across the boundary and the script then refused to
	// fill any of them, so a vault holding three logins for a site put three
	// passwords into the page and used none. Cleared on navigation, on choice,
	// and on refusal -- sec 13.3's "held only for the fill that asked".
	QList<credential> m_waiting;
	// The origin the waiting entries were fetched for. A choice that arrives
	// after the page has moved is answered with nothing rather than with a
	// password meant for somewhere else.
	QString m_waiting_origin;

	// **What the vault already holds for this site, passwords stripped.** Its
	// only job is to let a save update an existing entry instead of adding a
	// second one beside it -- see `keepass_protocol::uuid_for_login` and the
	// `uuid` field on `credential`. Unlike `m_waiting` these are not
	// credentials: name, login and the vault's entry id, with the password
	// deliberately not copied across, so sec 13.3's "held only for the fill
	// that asked" is not weakened by keeping them until the page moves.
	QList<credential> m_known;
	QString m_known_origin;

	// **Which login and password pairs the vault already holds here**, as
	// keyed digests rather than passwords, so a submit of what was just
	// filled is not offered for saving as though it were new. Without it
	// every sign-in with a filled login asked "Save the password?" about a
	// password already in the vault, and a prompt that is always wrong is
	// one people learn to dismiss, the real ones included. The key is random
	// per process, so a digest is no use outside this run. Same lifetime and
	// origin as `m_known`.
	QSet<QByteArray> m_known_secrets;

	// The pending fill is for an identifier-only page: deliver the login, not
	// the password.
	bool    m_identifier_only = false;
	// The login a first step was submitted with (see `note_login`).
	QString m_step_login;
	QString m_step_origin;
	qint64  m_step_at = 0;   // ms since the epoch
	bool    step_applies() const;
	QByteArray secret_digest(const QString &login, const QString &password) const;
	// The digest of the login being saved, added to the set once KeePassXC
	// says it stored it, so submitting it again does not ask again.
	QByteArray m_saving_secret;
	// A credential a page offered, held until a person answers the prompt. Same
	// discipline as `m_waiting`: cleared on navigation, on answer, and never
	// written anywhere until confirmed.
	credential m_offered;
	QString    m_offered_origin;

	// That a question was outstanding when the page moved -- **not** the
	// answers to it, which are gone by then. Two rules meet here and the suite
	// found the seam: credentials must not survive a navigation, and a user who
	// clicked something deserves to be told why nothing happened. Dropping the
	// passwords satisfies the first; one bool satisfies the second.
	bool m_choice_went_stale = false;
};
