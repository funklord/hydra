#include "settings_bundle.h"

#include "document_file.h"
#include "filter_list.h"
#include "policy.h"
#include "policy_engine.h"

#include <QFile>
#include <QFileInfo>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QStringList>
#include <QVariant>

namespace settings_bundle {

namespace {

const char *k_group_head    = "hydra";
const char *k_group_defaults = "defaults";
const char *k_group_sites    = "sites";
const char *k_group_filters  = "filters";
const char *k_group_prefs    = "preferences";

// The application's own settings, opened the same way the dialog opens them:
// by explicit scope rather than by application metadata, so where they live
// does not move if the app or organisation name is ever edited.
QSettings app_settings() {
	return QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
}

// The line encoding and the words for a setting live in `policy`, so this file
// and the policy file cannot drift apart about what "javascript:block" means.

}  // namespace

int current_format() { return 1; }

QString summary::describe() const {
	if (!ok())
		return error;
	QStringList bits;
	if (defaults)    bits << QString("%1 default%2").arg(defaults).arg(defaults == 1 ? "" : "s");
	if (sites)       bits << QString("%1 site exception%2").arg(sites).arg(sites == 1 ? "" : "s");
	if (filters)     bits << QString("%1 filter rule%2").arg(filters).arg(filters == 1 ? "" : "s");
	if (preferences) bits << QString("%1 preference%2").arg(preferences).arg(preferences == 1 ? "" : "s");
	return bits.isEmpty() ? QStringLiteral("nothing") : bits.join(", ");
}

summary write(const QString &path, const policy_engine *policy_in,
               const filter_list *filters) {
	summary out;
	// **QSettings makes a file of its own beside the one it writes**, and what
	// Android's picker gives has no beside: neither way worked on a phone
	// (2026-12-17). So by a file of ours, and that given or taken whole.
	if (document_file::is_document(path)) {
		QTemporaryDir dir;
		const QString here = dir.filePath(QStringLiteral("settings.ini"));
		out = write(here, policy_in, filters);
		QFile   made(here);
		QString why;
		if (out.ok() && (!made.open(QIODevice::ReadOnly) ||
		                 !document_file::write(path, document_file::whole(made), &why)))
			out.error = "Could not write the file: " + why;
		return out;
	}
	if (path.isEmpty()) {
		out.error = "No file name given.";
		return out;
	}

	// A fresh file rather than a merge into whatever was there: an export is a
	// picture of this machine now, and half of an older one underneath it would
	// be a picture of nothing.
	// `clear()` rather than `QFile::remove`, for the reason `policy_engine`
	// and `site_rules` both give: removing unlinks the old file immediately,
	// so an export written over a previous one leaves nothing at all if this
	// write then fails. Same erasure, queued, and written through QSaveFile in
	// one rename.
	QSettings f(path, QSettings::IniFormat);
	f.clear();

	f.beginGroup(k_group_head);
	f.setValue("format", current_format());
	f.setValue("program", "Hydra");
	f.endGroup();

	if (policy_in) {
		f.beginGroup(k_group_defaults);
		for (int i = 0; i < policy::feature_count(); ++i) {
			const auto feat = static_cast<policy::feature>(i);
			// What was chosen, as `policy_engine::save` writes: exporting every
			// value would pin the receiver to this build's defaults.
			const policy::setting chosen = policy_in->chosen_default(feat);
			if (chosen == policy::setting::unset)
				continue;
			f.setValue(policy::feature_name(feat), policy::setting_word(chosen));
			++out.defaults;
		}
		f.endGroup();

		f.beginGroup(k_group_sites);
		for (const policy_engine::rule &r : policy_in->rules()) {
			const QString line = policy::settings_to_line(r.bits);
			// A rule that says nothing is not an exception; see the settings
			// dialog, which does not list them either.
			if (line.isEmpty() || r.pattern.isEmpty())
				continue;
			f.setValue(r.pattern, line);
			++out.sites;
		}
		f.endGroup();
	}

	if (filters) {
		f.beginWriteArray(k_group_filters);
		int n = 0;
		for (const filter_rule &r : filters->rules()) {
			if (r.text.trimmed().isEmpty())
				continue;
			f.setArrayIndex(n++);
			f.setValue("rule", r.text);
			if (!r.note.isEmpty())
				f.setValue("note", r.note);
		}
		f.endArray();
		out.filters = n;
	}

	// Everything the settings dialog stores, verbatim and by key, so a
	// preference added later travels without this file being taught about it.
	QSettings app = app_settings();
	f.beginGroup(k_group_prefs);
	for (const QString &key : app.allKeys()) {
		f.setValue(key, app.value(key));
		++out.preferences;
	}
	f.endGroup();

	f.sync();
	if (f.status() != QSettings::NoError || !QFileInfo::exists(path))
		out.error = "Could not write " + path;
	return out;
}

summary read(const QString &path, policy_engine *policy_out, filter_list *filters) {
	summary out;
	if (document_file::is_document(path)) {
		QTemporaryDir dir;
		const QString here = dir.filePath(QStringLiteral("settings.ini"));
		QFile         given(path);
		QString       why;
		if (!given.open(QIODevice::ReadOnly) || !document_file::write(here, document_file::whole(given), &why)) {
			out.error = "Could not read that file: " + (why.isEmpty() ? given.errorString() : why);
			return out;
		}
		return read(here, policy_out, filters);
	}
	if (!QFileInfo::exists(path)) {
		out.error = "No such file: " + path;
		return out;
	}

	QSettings f(path, QSettings::IniFormat);
	// **`status()` is lazy, and only `allKeys()` forces the parse.** This
	// check sat above the first access and could never fire; what refused a
	// damaged file was the marker comparison below, since an unparseable INI
	// answers every `value()` with the default, the format reads 0, and the
	// unmarked-file arm turns it away -- correctly, and with the wrong
	// sentence, telling somebody their backup belongs to another program when
	// it is their backup and it is broken.
	//
	// Measured on this Qt against four files -- a line of prose, prose
	// carrying an `=`, a JSON document and a valid INI: `status()` is NoError
	// before any access AND after `value()` for all four, and becomes
	// FormatError after `allKeys()` for the three that are not INI. The
	// version of this note that used to stand in three files said `value()`
	// forced it, with "measured" beside it, and it did not.
	f.allKeys();
	if (f.status() != QSettings::NoError) {
		out.error = "That file is not readable as settings.";
		return out;
	}

	const int format = f.value(QString(k_group_head) + "/format", 0).toInt();
	if (format == 0) {
		// Refusing an unmarked file is the point: any INI would otherwise be
		// accepted and silently apply nothing, which looks identical to a
		// successful import of an empty backup.
		out.error = "That does not look like a Hydra settings file.";
		return out;
	}
	if (format > current_format()) {
		out.error = QString("That file is from a newer version (format %1, this "
		                     "build reads %2).")
		                .arg(format)
		                .arg(current_format());
		return out;
	}

	if (policy_out) {
		f.beginGroup(k_group_defaults);
		for (const QString &key : f.allKeys()) {
			const policy::feature feat = policy::feature_from_name(key);
			const policy::setting want = policy::setting_from_word(f.value(key).toString());
			// A global default is always allow or block; "default" there would
			// point at itself, so an unreadable word is skipped rather than
			// guessed at.
			if (feat == policy::feature::count || want == policy::setting::unset)
				continue;
			policy_out->set_global_default(feat, want);
			++out.defaults;
		}
		f.endGroup();

		f.beginGroup(k_group_sites);
		for (const QString &pattern : f.allKeys()) {
			// A comma in an INI value means "list" to QSettings. It quotes what
			// *this* writes, so our own files round-trip -- but a person editing
			// the file by hand will not quote anything, and the whole reason for
			// choosing a readable format is that they will edit it. Taking the
			// value as a list and rejoining reads both spellings.
			const QVariant raw = f.value(pattern);
			const QString joined = raw.typeId() == QMetaType::QStringList
			                           ? raw.toStringList().join(',')
			                           : raw.toString();
			const QStringList parts = joined.split(',', Qt::SkipEmptyParts);
			int applied = 0;
			for (const QString &part : parts) {
				const QStringList kv = part.split(':');
				if (kv.size() != 2)
					continue;
				const policy::feature feat =
				  policy::feature_from_name(kv[0].trimmed());
				const policy::setting want = policy::setting_from_word(kv[1]);
				if (feat == policy::feature::count)
					continue;
				policy_out->set_setting(pattern, feat, want);
				++applied;
			}
			if (applied)
				++out.sites;
		}
		f.endGroup();
	}

	if (filters) {
		const int n = f.beginReadArray(k_group_filters);
		for (int i = 0; i < n; ++i) {
			f.setArrayIndex(i);
			filter_rule r;
			if (!filter_list::parse_rule(f.value("rule").toString(), &r))
				continue;
			r.note = f.value("note").toString();
			// `add` already refuses a duplicate, which is what makes reading a
			// backup twice harmless.
			if (!filters->contains(r.text)) {
				filters->add(r);
				++out.filters;
			}
		}
		f.endArray();
	}

	QSettings app = app_settings();
	f.beginGroup(k_group_prefs);
	for (const QString &key : f.allKeys()) {
		// **The same rejoin the `[sites]` group does, and for the same
		// reason.** A comma in an INI value means "list" to QSettings. It
		// quotes what this file writes, so an export and import round-trips
		// -- but a person editing the bundle by hand will not quote, and then
		// `value()` hands back a `QStringList` where a string was stored. The
		// app keeps it as a list, and `toString()` on a list of more than one
		// element is **empty**, so the preference is not mistyped but lost.
		//
		// `torrent/listen_interfaces` is the one that makes this concrete
		// rather than theoretical: libtorrent's format for it is
		// comma-separated, `0.0.0.0:6881,[::]:6881`, so a hand-edited bundle
		// empties it. `player/custom_command` and `downloads/directory` are
		// the same hazard whenever a command or a folder name has a comma in
		// it.
		//
		// Joining is right for every key here because none of them is a
		// list: the whole surface is scalars -- the player and its command,
		// the download directory, four torrent values, four AI values, the
		// kiosk block, the search template, two booleans and two integers.
		// If a list-valued preference is ever added, this is where it has to
		// be reconsidered.
		const QVariant raw = f.value(key);
		app.setValue(key, raw.typeId() == QMetaType::QStringList
		                       ? QVariant(raw.toStringList().join(','))
		                       : raw);
		++out.preferences;
	}
	f.endGroup();
	app.sync();

	return out;
}

}  // namespace settings_bundle
