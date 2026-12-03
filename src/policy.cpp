#include "policy.h"

#include <QStringList>

namespace policy {

namespace {

// `ask_phrase` is what a permission prompt says the site wants to do, and its
// presence is also the answer to "can this feature be set to ask at all?".
//
// **One field doing both jobs, deliberately.** The alternative was a separate
// list of promptable features somewhere in the UI, which is a second copy of a
// fact -- and the failure mode of the copy going stale is a feature offered as
// `ask` that no prompt has words for, or words written for a feature the
// combo box will not let anybody select.
//
// Explicitly `nullptr` on the twelve settings that are decided in advance and
// never interrupt anybody. Leaving the member off worked -- C++ value-initialises
// it -- and cost twelve `-Wmissing-field-initializers` in a build that carries
// none, which is a warning worth having: it is the one that notices a field
// added to this struct and forgotten in every row below.
struct info {
	const char *name;
	const char *label;
	const char *help;
	const char *ask_phrase;
};

const info k_info[] = {
	{ "javascript", "JavaScript",
		"Scripts a site runs. Most of the modern web stops working without it, "
		"which is exactly why it is worth turning off for a few sites.",
		nullptr },
	{ "cookies", "Cookies",
		"What a site may store to recognise you when you come back.",
		nullptr },
	{ "thirdPartyCookies", "Third-party cookies",
		"Cookies set by other sites embedded in this one — the ordinary way "
		"tracking follows you from one site to the next.",
		nullptr },
	{ "ads", "Ads / trackers",
		"Requests to known ad and tracking hosts, plus any filter rules you have "
		"accepted. Allowing them here also turns off those rules for the site.",
		nullptr },
	{ "popups", "Popups",
		"Windows a page opens on its own, rather than because you clicked.",
		nullptr },
	{ "images", "Images",
		"Pictures. Blocking them is faster and leaves some pages unreadable.",
		nullptr },
	{ "autoplay", "Autoplay media",
		"Video and audio that starts playing without being asked.",
		nullptr },
	{ "geolocation", "Location",
		"Where you are, when a page asks for it.",
		"know where you are" },
	{ "camera", "Camera",
		"Seeing through the camera, when a page asks.",
		"use your camera" },
	{ "microphone", "Microphone",
		"Listening through the microphone, when a page asks.",
		"use your microphone" },
	{ "notifications", "Notifications",
		"Messages a site can put on your desktop, including after you have left "
		"it.",
		"send you notifications" },
	{ "referer", "Referer header",
		"Telling a site which page you arrived from.",
		nullptr },
	{ "autofill", "Password autofill",
		"Filling saved logins from KeePassXC. Limited to HTTPS pages unless that "
		"requirement is turned off, because filling a password over plain HTTP "
		"puts it on the wire.",
		nullptr },
	{ "extractorFetch", "Extractor may fetch",
		"Lets a learned extractor fetch a manifest the page had already asked "
		"for, which is what streams hidden behind one need.",
		nullptr },
	{ "cookieNotices", "Cookie consent banners",
		"The \"do you want to accept cookies?\" banner itself. Blocking it means "
		"Hydra answers it for you, taking the least permissive option the site "
		"actually offers.",
		nullptr },
	{ "clipboardRead", "Clipboard reading",
		"Whether a site may read what you have copied. Writing to the "
		"clipboard is not this: a page can always put something there, and "
		"only reading tells it what you had.",
		"read your clipboard" },
	{ "pointerLock", "Pointer lock",
		"Whether a site may capture the mouse pointer, which is what a game "
		"or a map view does to look around. Escape gives it back.",
		"take over your mouse pointer" },
	{ "screenShare", "Screen sharing",
		"Whether a site may capture a screen or a window to send to the people "
		"you are talking to. Allowing it does not choose what to share: that is "
		"a separate question, asked every time, and it is the answer to that one "
		"the page actually receives.",
		"share your screen or a window" },
	{ "desktopSite", "Request desktop site",
		"Tell this site the browser is a desktop one. Some sites refuse a phone "
		"outright whatever it is running -- Teams sends a mobile browser to a "
		"\"not supported\" page before it serves anything -- and this is the "
		"only thing that opens them. The View menu has the same switch for one "
		"tab; this is the standing answer for a site.",
		nullptr },
	{ "autoDetectMedia", "Auto-detect media",
		"Whether to watch this site's requests for video and audio worth "
		"saving. Turning it off empties the media badge here; it does not "
		"stop the page playing anything.",
		nullptr },
	{ "skipSponsorSegments", "Skip sponsor segments",
		"Skip the sponsored stretches inside a video, using times other people "
		"have submitted to a community database. Off everywhere until you turn "
		"it on, because it asks that database about each video — by a short "
		"hash shared with thousands of others, so it is not told which one.",
		nullptr },
	{ "webrtcLocal", "Local network addresses",
		"Whether calls and other direct connections on this site may use, and so "
		"reveal, this machine's addresses on your local network. They work without "
		"them; two machines on one network may go the long way round.",
		nullptr },
	{ "fingerprinting", "Exact machine details",
		"Whether scripts on this site read this machine exactly -- what it "
		"draws on a canvas, how it renders 3D and sound, the size of its screen "
		"-- which together recognise you without a cookie. Blocked, they read "
		"it with faint noise that differs for every site and every session, "
		"invisible and inaudible. A site that checks its own pixels, such as "
		"some image editors, may want it allowed.",
		nullptr },
};

// **The pairing that nothing was holding.** Every accessor below bounds its
// index against `feature_count()` -- the size of the *enum* -- and then reads
// `k_info`, whose size is the number of rows written here. Those are two
// different numbers and they were kept equal by nobody: a feature added to the
// enum without a row makes the second smaller than the first, and the bounds
// check passes an index straight off the end of the array.
//
// The existing test said the cost of forgetting a row was "a control with a
// blank label". That was the optimistic reading. It is an out-of-bounds read,
// and it would first show up as a label that is whatever follows the table in
// memory.
//
// A compile error is the right home for it: the failure is a pairing between
// two lists in one translation unit, which is exactly what a static assertion
// can see and no runtime check can prevent.
static_assert(sizeof(k_info) / sizeof(k_info[0]) ==
                static_cast<size_t>(feature::count),
               "every policy::feature needs a row in k_info, in enum order");

}  // namespace

const char *feature_name(feature f) {
	const int i = static_cast<int>(f);
	if (i < 0 || i >= feature_count())
		return "";
	return k_info[i].name;
}

const char *feature_label(feature f) {
	const int i = static_cast<int>(f);
	if (i < 0 || i >= feature_count())
		return "";
	return k_info[i].label;
}

// Null where the feature is never prompted for; see the note on `info`.
const char *ask_phrase(feature f) {
	const int i = static_cast<int>(f);
	if (i < 0 || i >= feature_count())
		return nullptr;
	return k_info[i].ask_phrase;
}

bool can_ask(feature f) { return ask_phrase(f) != nullptr; }

const char *feature_help(feature f) {
	const int i = static_cast<int>(f);
	if (i < 0 || i >= feature_count())
		return "";
	return k_info[i].help;
}

const char *setting_word(setting s) {
	switch (s) {
		case setting::allow: return "allow";
		case setting::block: return "block";
		case setting::ask:   return "ask";
		case setting::unset: break;
	}
	return "default";
}

setting setting_from_word(const QString &word) {
	const QString w = word.trimmed();
	if (w.compare("allow", Qt::CaseInsensitive) == 0) return setting::allow;
	if (w.compare("block", Qt::CaseInsensitive) == 0) return setting::block;
	if (w.compare("ask",   Qt::CaseInsensitive) == 0) return setting::ask;
	return setting::unset;
}

QString settings_to_line(quint64 bits) {
	QStringList parts;
	for (int i = 0; i < feature_count(); ++i) {
		const auto f = static_cast<feature>(i);
		const setting s = get_setting(bits, f);
		if (s == setting::unset)
			continue;
		parts << QString("%1:%2").arg(feature_name(f), setting_word(s));
	}
	return parts.join(", ");
}

quint64 settings_from_line(const QString &line) {
	quint64 bits = 0;
	for (const QString &part : line.split(',', Qt::SkipEmptyParts)) {
		const QStringList kv = part.split(':');
		if (kv.size() != 2)
			continue;   // one unreadable field costs only itself
		const feature f = feature_from_name(kv[0].trimmed());
		const setting s = setting_from_word(kv[1]);
		if (f == feature::count || s == setting::unset)
			continue;
		bits = with_setting(bits, f, s);
	}
	return bits;
}

feature feature_from_name(const QString &name) {
	for (int i = 0; i < feature_count(); ++i)
		if (name == QLatin1String(k_info[i].name))
			return static_cast<feature>(i);
	return feature::count;
}

}  // namespace policy
