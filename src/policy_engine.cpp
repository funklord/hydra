#include "policy_engine.h"

#include <QFile>
#include <QReadLocker>
#include <QWriteLocker>
#include <QVariant>
#include <QSettings>
#include <QFileInfo>
#include <QStringList>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

using policy::feature;
using policy::setting;

namespace {

// The words for a setting live in `policy` now, shared with the settings
// bundle so the two files cannot disagree about what "block" is called.
//
// **This was a second copy of that mapping, sitting under that comment.** It
// knew "allow" and "block" and nothing else, so when `ask` was added the two
// disagreed immediately and silently: a stored `ask` read back as `unset`,
// which now means block. Delegating removes the copy rather than teaching it
// the third word, because teaching it would leave the fourth to be found later.

}  // namespace

policy_engine::policy_engine(QObject *parent) : QObject(parent) {
	// Sensible privacy-leaning defaults (architecture doc sec 7.2). Flip
	// JavaScript to block here to run in per-site "whitelist mode".
	set_global_default(feature::javascript,          setting::allow);
	set_global_default(feature::cookies,             setting::allow);
	set_global_default(feature::third_party_cookies, setting::block);
	set_global_default(feature::ads,                 setting::block);
	set_global_default(feature::popups,              setting::block);
	set_global_default(feature::images,              setting::allow);
	set_global_default(feature::autoplay,            setting::block);
	// **Ask, where the capability is real and a prompt can reach somebody.**
	// These were `block`, which is the right thing to do in the absence of an
	// answer and was never meant to be the answer. A blocked camera reaches the
	// page as a `NotAllowedError` and reaches the person as nothing at all, so
	// a video call that Hydra deliberately stopped is indistinguishable from
	// one that is simply broken -- which is exactly how it presented here, and
	// cost a diagnosis before the cause was found to be this line.
	//
	// Privacy-leaning is still the default and this does not weaken it: nothing
	// is granted, the question is merely put to the person it belongs to, once
	// per site, refused by default if the dialog is dismissed.
	set_global_default(feature::geolocation,         setting::ask);
	// **Camera and microphone do not prompt per site, on instruction.** They
	// briefly did, and that was the wrong shape: per-site control already exists
	// and is a menu somebody opens deliberately -- the shield -- so a second
	// per-site question, raised as an interruption mid-call, asks again what the
	// shield already answers.
	//
	// The consent that belongs in front of a person here is the *application's*:
	// may Hydra use the camera at all. That is the operating system's dialog,
	// Android's runtime permission, and `android_view::request_capture` already
	// requests it -- which is what the shield refusing first was preventing from
	// ever being seen.
	//
	// So `allow` means "the shield does not stand in the way", not "any site may
	// have it": on Android the OS gate is still in front, and on either platform
	// a site can be blocked from the shield menu, which is where that decision
	// was always meant to live.
	//
	// **The desktop has no equivalent gate**, so this is a real loosening there
	// and is recorded as one: a desktop page that asks for the camera now gets
	// it without anything in front of the person. `setting::ask` remains in the
	// model and is offered by both settings surfaces, so restoring a prompt for
	// either feature is one word in `policy.ini`.
	set_global_default(feature::camera,              setting::allow);
	set_global_default(feature::microphone,          setting::allow);
	// Both were denied by a `default:` arm in the engine backend before they
	// were features at all, so blocking here changed nothing and only made
	// the refusal a decision somebody can see and overrule.
	//
	// **Clipboard reading stays blocked, and not out of caution.** The engine
	// gates it behind `JavascriptCanAccessClipboard` and `JavascriptCanPaste`,
	// neither of which this project enables, so the permission request never
	// arrives -- `ask` here would be a setting offering a prompt that cannot
	// fire. Blocked says the true thing. When those engine settings are turned
	// on this becomes the wrong default and should move with them.
	set_global_default(feature::clipboard_read,      setting::block);
	// Pointer lock asks. It is a real capability the engine does deliver, it is
	// always the result of a deliberate click, and Escape takes it back -- so
	// one prompt per site, remembered, is the whole cost.
	//
	// The plan for this was `allow` plus a transient "press Escape" notice,
	// which is what other browsers do and is better. It is not what shipped
	// here, because the notice is UI that does not exist yet and `allow`
	// without it is a silent grant -- the precise failure this whole change
	// exists to remove, pointed the other way. `ask` until there is something
	// to show.
	set_global_default(feature::pointer_lock,        setting::ask);
	// Asks, like the camera, and for a stronger version of the same reason: a
	// shared screen carries whatever else is on it -- other windows, other
	// people's messages, a password manager left open. Answering it in advance
	// for every site is not something anybody can sensibly do.
	set_global_default(feature::screen_share,        setting::ask);
	// Blocked, meaning "ask as a phone", which is what this browser honestly is.
	// A site that needs otherwise is a per-site decision somebody makes.
	set_global_default(feature::desktop_site,        setting::block);
	// **Notifications are blocked here and raised by whoever can deliver them.**
	//
	// Chromium treats a missing notification presenter as success: the page's
	// notification resolves and goes nowhere. So the honest default depends on
	// something this class cannot see, and must not guess -- the desktop build
	// installs `qtwebengine_notifications` against the session bus and lifts
	// this to `ask` in `main()` when that succeeds, while the Android build has
	// no presenter and leaves it exactly here.
	//
	// Blocked is therefore the floor rather than the answer, and it is the right
	// floor: prompting somebody to grant a capability the browser cannot honour
	// is worse than refusing it, because the refusal is at least true.
	set_global_default(feature::notifications,       setting::block);
	// Allow: the media badge is a headline feature and a browser that noticed
	// nothing until told to would be the wrong default entirely.
	set_global_default(feature::media_detect,        setting::allow);
	// Block, and this is the one default in this list that is about somebody
	// else's server rather than about the page. Turning it on is a decision to
	// ask a community database about each video; the shield is where that
	// decision belongs, and silence is the only honest value until it is made.
	set_global_default(feature::sponsor_skip,        setting::block);
	// Block means "answer it and get it out of the way", which is what almost
	// everyone wants from a consent banner and is the whole point of the option.
	set_global_default(feature::cookie_notices,      setting::block);
	set_global_default(feature::referer,             setting::allow);
	set_global_default(feature::webrtc_local,        setting::block);
	set_global_default(feature::fingerprinting,      setting::block);
	// Autofill defaults on; the per-site tri-state and the strict origin gate
	// are what actually govern it (sec 13.3).
	set_global_default(feature::autofill,            setting::allow);
	// The helper tier is off until a site is explicitly trusted with it: it is
	// the only feature here that lets generated code cause a request. The DOM
	// half of sec 11.5.1 has no default here because it has no permission -- it is
	// designed and unbuilt, and a default for a capability that does not exist
	// is a setting nothing can honour.
	set_global_default(feature::extractor_fetch,     setting::block);

	// All of the above is what nobody chose.
	m_built_in_defaults = m_global_defaults;
	m_global_defaults   = 0;
}

QString policy_engine::etld_plus_one(const QString &host) {
	const QStringList labels = host.split('.', Qt::SkipEmptyParts);
	if (labels.size() <= 2)
		return host;
	return labels.mid(labels.size() - 2).join('.');
}

// **Two spellings of one host used to be two hosts here**, and the way that
// failed is the dangerous one: a rule that stores cleanly, lists in the
// settings dialog and governs nothing. For a feature that defaults to allow,
// a block that does not block is the worse of the two ways to be wrong.
//
// A hostname is case-insensitive -- RFC 4343 -- and `==`/`endsWith` are not,
// so a pattern or a host carrying a capital matched nothing. And `QUrl` keeps
// a trailing dot: measured, `QUrl("https://example.com./x").host()` is
// `"example.com."`, which is the same host as `example.com` to every resolver
// and was a different one to this. Both are normalised here rather than at
// the callers, because a matcher that needs everyone to remember is one that
// stops being right the first time somebody gets a host from a header
// instead of from a URL.
//
// Storage is left alone: the pattern is kept as it was given, so the dialog
// shows what the person wrote.
static QString fold_host(const QString &h) {
	QString out = h.toLower();
	if (out.endsWith('.'))
		out.chop(1);
	return out;
}

bool policy_engine::match_pattern(const QString &pattern, const QString &host, int &specificity) {
	if (pattern == "*") {
		specificity = 0;
		return true;
	}
	const QString folded_host = fold_host(host);
	if (pattern.startsWith("*.")) {
		const QString dom = fold_host(pattern.mid(2));
		if (folded_host == dom || folded_host.endsWith("." + dom)) {
			specificity = dom.count('.') + 1;   // more labels = more specific
			return true;
		}
		return false;
	}
	if (fold_host(pattern) == folded_host) {
		specificity = folded_host.count('.') + 100;   // exact beats any wildcard
		return true;
	}
	return false;
}

// Folded for the same reason `match_pattern` folds, and the cost of not
// doing it is worse here than a rule that misses: `set_setting` uses this to
// decide whether to update a rule or add one, so two spellings of a host
// became two rules both matching it -- and `effective_setting` keeps the
// first of two with equal specificity, so the second governed nothing while
// sitting in the list looking as though it did.
policy_engine::rule *policy_engine::find_rule(const QString &pattern) {
	const QString want = fold_host(pattern);
	for (rule &r : m_rules)
		if (fold_host(r.pattern) == want)
			return &r;
	return nullptr;
}

const policy_engine::rule *policy_engine::find_rule(const QString &pattern) const {
	const QString want = fold_host(pattern);
	for (const rule &r : m_rules)
		if (fold_host(r.pattern) == want)
			return &r;
	return nullptr;
}

setting policy_engine::effective_setting(feature f, const QString &host) const {
	// The cross-thread entry point: Android's interceptor reaches this from a
	// network thread while the UI thread may be adding a rule. See the header.
	QReadLocker locker(&m_lock);
	return effective_setting_unlocked(f, host);
}

setting policy_engine::effective_setting_unlocked(feature f,
                                                   const QString &host) const {
	setting best = setting::unset;
	int best_spec = -1;
	for (const rule &r : m_rules) {
		const setting s = policy::get_setting(r.bits, f);
		if (s == setting::unset)
			continue;
		int spec = -1;
		if (match_pattern(r.pattern, host, spec) && spec > best_spec) {
			best_spec = spec;
			best = s;
		}
	}
	if (best != setting::unset)
		return best;
	return global_default_unlocked(f);
}

// **Only `allow` allows, which is a change and the point of it.** This read
// `!= block`, so any state that was not a refusal was a grant -- and with
// `ask` in the vocabulary that would have made "consult the person" mean
// "yes" for every caller that cannot consult anybody. Most callers cannot:
// the request filter answering a load has no user in front of it.
//
// So this is the question for code that must decide now, and it fails closed.
// Code that *can* ask calls `effective_setting` and handles `ask` itself.
bool policy_engine::has_own_rule(const QString &host) const {
	if (host.isEmpty())
		return false;
	QReadLocker hold(&m_lock);
	for (const rule &r : m_rules) {
		int spec = -1;
		// `unset` is 0 in every two-bit field, so a rule that says nothing
		// about any feature is all zeros.
		if (r.bits != 0 && r.pattern != QLatin1String("*") &&
		    match_pattern(r.pattern, host, spec))
			return true;
	}
	return false;
}

bool policy_engine::is_allowed(feature f, const QString &host) const {
	return effective_setting(f, host) == setting::allow;
}

// **Unset fails closed.** It used to answer `allow`, which never bit because
// every feature is given an explicit default in the constructor -- but that is
// a property of one function agreeing with another, not a guarantee. A feature
// added without a constructor line would have been granted to every site
// silently, and the failure would look like the feature working.
setting policy_engine::global_default(feature f) const {
	QReadLocker locker(&m_lock);
	return global_default_unlocked(f);
}

setting policy_engine::global_default_unlocked(feature f) const {
	const setting chosen = policy::get_setting(m_global_defaults, f);
	if (chosen != setting::unset)
		return chosen;
	const setting s = policy::get_setting(m_built_in_defaults, f);
	return s == setting::unset ? setting::block : s;
}

// Stores what it is given. The normalising this used to do -- anything not
// `block` becomes `allow` -- would have thrown `ask` away on the way in, and
// silently: the setter would accept it and the getter would answer `allow`.
void policy_engine::set_global_default(feature f, setting s) {
	{
		QWriteLocker locker(&m_lock);
		set_global_default_unlocked(f, s);
	}
	emit changed();   // outside the lock: a slot may ask this class a question
}

void policy_engine::set_global_default_unlocked(feature f, setting s) {
	m_global_defaults = policy::with_setting(m_global_defaults, f, s);
}

setting policy_engine::built_in_default(feature f) const {
	QReadLocker locker(&m_lock);
	const setting s = policy::get_setting(m_built_in_defaults, f);
	return s == setting::unset ? setting::block : s;
}

void policy_engine::set_built_in_default(feature f, setting s) {
	{
		QWriteLocker locker(&m_lock);
		m_built_in_defaults = policy::with_setting(m_built_in_defaults, f, s);
	}
	emit changed();
}

setting policy_engine::chosen_default(feature f) const {
	QReadLocker locker(&m_lock);
	return policy::get_setting(m_global_defaults, f);
}

setting policy_engine::setting_for(const QString &pattern, feature f) const {
	QReadLocker locker(&m_lock);
	const rule *r = find_rule(pattern);
	return r ? policy::get_setting(r->bits, f) : setting::unset;
}

void policy_engine::set_setting(const QString &pattern, feature f, setting s) {
	{
		// The write that made the old note wrong: `push_back` can reallocate,
		// and a reader walking the vector is walking the buffer it frees.
		QWriteLocker locker(&m_lock);
		rule *r = find_rule(pattern);
		if (!r) {
			m_rules.push_back({pattern, 0});
			r = &m_rules.last();
		}
		r->bits = policy::with_setting(r->bits, f, s);
	}
	emit changed();
}

// The on-disk format this build writes and is willing to read. One place,
// because a number written in one function and compared in another is two
// numbers as soon as one of them moves.
static constexpr int k_format = 1;

bool policy_engine::load_json(const QString &path) {
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return false;
	const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject())
		return false;
	const QJsonObject root = doc.object();

	const QJsonObject gd = root.value("globalDefaults").toObject();
	for (auto it = gd.begin(); it != gd.end(); ++it) {
		const feature f = policy::feature_from_name(it.key());
		if (f != feature::count)
			set_global_default_unlocked(f,
			                             policy::setting_from_word(it.value().toString()));
	}

	m_rules.clear();
	const QJsonArray arr = root.value("rules").toArray();
	for (const QJsonValue &v : arr) {
		const QJsonObject o = v.toObject();
		rule r;
		r.pattern = o.value("pattern").toString();
		if (r.pattern.isEmpty())
			continue;
		const QJsonObject settings = o.value("settings").toObject();
		for (auto it = settings.begin(); it != settings.end(); ++it) {
			const feature f = policy::feature_from_name(it.key());
			if (f != feature::count)
				r.bits = policy::with_setting(r.bits, f, policy::setting_from_word(it.value().toString()));
		}
		m_rules.push_back(r);
	}
	return true;   // `load` emits changed() once, after releasing the lock
}


bool policy_engine::load(const QString &path) {
	bool ok = false;
	{
		QWriteLocker locker(&m_lock);
		ok = load_unlocked(path);
	}
	if (ok)
		emit changed();   // outside the lock, as every mutation here does
	return ok;
}

// Assumes the write lock. It replaces the whole rule set, which is the harshest
// version of the hazard the header describes: a reader mid-walk would be
// walking a vector that is being cleared and refilled.
bool policy_engine::load_unlocked(const QString &path) {
	// INI first, and the old JSON if that is what is there.
	//
	// The file moved from JSON to INI because everything in it is a value or a
	// line of them, and a key=value file can be read and repaired by a person
	// with no tools. The migration is not a separate step anybody has to run:
	// a JSON file at the old path is read once, and the next save writes INI.
	// Losing somebody's site rules to a format change would be the worst
	// possible way to make a file more readable.
	if (QFileInfo::exists(path)) {
		QSettings f(path, QSettings::IniFormat);
		// **`status()` is lazy, and only `allKeys()` forces the parse.**
		// Measured on this Qt against four files -- a line of prose, prose
		// carrying an `=`, a JSON document and a valid INI: `status()` is
		// NoError before any access AND after `value()` for all four, and
		// becomes FormatError after `allKeys()` for the three that are not
		// INI. So a status check written above the first access is inert, and
		// one written after a `value()` is inert too.
		//
		// This comment used to say `value()` forced it, in three files at
		// once, with "measured" beside it. It was not: what refused a damaged
		// file here was the marker comparison below, and the status check had
		// never fired in any of them. `annoyance_log` is the one that had it
		// right, and it is the one that calls `allKeys()`.
		f.allKeys();
		const QString kind = f.value("hydra/kind").toString();
		if (f.status() == QSettings::NoError && kind == "policy") {
			// **The format number was written and read by nobody, and `save()`
			// calls `clear()`.** So a file from a newer build was read for the
			// parts this one understands and then rewritten *without the rest*
			// -- every per-site rule for a feature this build does not have,
			// deleted, on the first change made anywhere. `settings_bundle`
			// already refuses a newer format and names both numbers; this is
			// that discipline in the store that holds the rules themselves.
			//
			// A missing number means 1, not "refuse": the file is meant to be
			// readable and repairable by hand, `hydra/kind` is what says it is
			// ours, and somebody editing it should not have to know about a
			// version marker.
			//
			// Returning false is what makes this safe rather than merely loud:
			// the caller hands it to `keep_or_disown`, which gives up the path
			// and says so, leaving the file exactly as it was.
			const int format = f.value("hydra/format", k_format).toInt();
			if (format > k_format) {
				qCritical("policy: %s is format %d and this build reads %d; "
				           "refusing to read it, because saving would rewrite it "
				           "without the parts it does not understand",
				           qPrintable(path), format, k_format);
				return false;
			}
			m_rules.clear();
			// What the file does not name follows the build.
			m_global_defaults = 0;
			f.beginGroup("defaults");
			for (const QString &key : f.allKeys()) {
				const feature fe = policy::feature_from_name(key);
				const setting st = policy::setting_from_word(f.value(key).toString());
				if (fe != feature::count && st != setting::unset)
					set_global_default_unlocked(fe, st);   // the lock is held
			}
			f.endGroup();
			f.beginGroup("sites");
			for (const QString &pattern : f.allKeys()) {
				// A comma means "list" to QSettings, and a hand-edited file will
				// not be quoted; taking it as a list and rejoining reads both.
				const QVariant raw = f.value(pattern);
				const QString line = raw.typeId() == QMetaType::QStringList
				                         ? raw.toStringList().join(',')
				                         : raw.toString();
				rule r;
				r.pattern = pattern;
				r.bits    = policy::settings_from_line(line);
				if (!r.pattern.isEmpty() && r.bits != 0)
					m_rules.push_back(r);
			}
			f.endGroup();
			return true;   // `load` emits changed() once, after unlocking
		}
	}

	// The legacy path: same name with .json, or the given file if it is JSON.
	if (load_json(path))
		return true;
	QString legacy = path;
	if (legacy.endsWith(".ini"))
		legacy.chop(4), legacy += ".json";
	return legacy != path && load_json(legacy);
}

bool policy_engine::save(const QString &path) const {
	// **`clear()` rather than removing the file, which is the same intent
	// without the hole.** Both exist to drop keys the previous save wrote and
	// this one does not -- a rule the user deleted, or the JSON this file used
	// to be -- since `setValue` alone only adds and overwrites. The difference
	// is when the old contents stop existing: `QFile::remove` unlinks them
	// immediately, so from there until `sync()` the machine has no policy file
	// at all, and a process killed inside that window comes back with every
	// site on its defaults. `clear()` queues the same erasure inside the
	// QSettings object, and `sync()` then writes the whole result through
	// QSaveFile in one rename -- the old policy is never gone until the new
	// one is there.
	//
	// It also stops lying to the QSettings cache, which keys a shared
	// QConfFile on the path: removing the file behind its back left the
	// cached object describing a file that was not there.
	// Read-locked for the same reason the reads are: this walks `m_rules`, and
	// a save racing a rule the user has just added would walk a freed buffer.
	QReadLocker locker(&m_lock);

	QSettings f(path, QSettings::IniFormat);
	f.clear();
	f.setValue("hydra/format", k_format);
	f.setValue("hydra/kind", "policy");

	f.beginGroup("defaults");
	for (int i = 0; i < policy::feature_count(); ++i) {
		const auto fe = static_cast<feature>(i);
		// **Only what somebody chose**, and all of that. Writing every default
		// pinned the build that first ran here, so no later one reached anybody,
		// and a floor chosen by nobody came back over a capability the machine
		// had since gained. Comparing against the default instead lost a choice
		// that matched it.
		const setting chosen = policy::get_setting(m_global_defaults, fe);
		if (chosen != setting::unset)
			f.setValue(policy::feature_name(fe), policy::setting_word(chosen));
	}
	f.endGroup();

	f.beginGroup("sites");
	for (const rule &r : m_rules) {
		const QString line = policy::settings_to_line(r.bits);
		if (line.isEmpty())
			continue;   // a rule that says nothing is not written
		f.setValue(r.pattern, line);
	}
	f.endGroup();

	f.sync();
	return f.status() == QSettings::NoError;
}
