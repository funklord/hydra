// A KeePass file opened, changed and written by Hydra (kdbx_file.h, vault.h,
// project.md #vault-file), and a page's login filled from it.
//
// **Every file here is made for the run and dies with it.** Where
// `keepassxc-cli` is installed it makes some of them and reads the rest back,
// which is the half of this that is not our own word for our own format; a
// machine without it says so with a skip line.
#include "autofill_controller.h"
#include "kdbx_file.h"
#include "policy_engine.h"
#include "data_dirs.h"
#include "vault.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#ifdef HYDRA_HAVE_SODIUM
#include <sodium.h>
#endif
#include <cstdio>
#include <functional>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static const QString word = QStringLiteral("throwaway fixture");

static QByteArray bytes_of(const QString &path) {
	QFile f(path);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
static bool put(const QString &path, const QByteArray &b) {
	QFile f(path);
	return f.open(QIODevice::WriteOnly) && f.write(b) == b.size();
}

template <typename fn>
static bool wait_for(fn done, int ms = 120000) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < ms) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		QThread::msleep(5);
	}
	return done();
}

// KeePassXC's own program on one of our files; null where there is none.
static QString cli(const QStringList &args, const QStringList &typed = { word }, int *code = nullptr) {
	QProcess p;
	p.setProcessChannelMode(QProcess::SeparateChannels);
	p.start(QStringLiteral("keepassxc-cli"), args);
	p.write((typed.join('\n') + '\n').toUtf8());
	p.closeWriteChannel();
	p.waitForFinished(120000);
	if (code)
		*code = p.exitCode();
	return QString::fromUtf8(p.readAllStandardOutput());
}

static kdbx::entry titled(const QList<kdbx::entry> &all, const QString &title) {
	for (const kdbx::entry &e : all)
		if (e.title == title)
			return e;
	return {};
}

static void the_format() {
	section("a file of our own");
	QString   error;
	kdbx::key k;
	k.set_password(word);
	kdbx::file f = kdbx::file::create(k, "Mine", &error);
	check(error.isEmpty() && f.name() == "Mine" && f.about() == "KDBX 4.0, AES-256, Argon2id", "made: " + f.about());
	kdbx::entry e;
	e.title = "Bank"; e.login = "ann"; e.password = QString::fromUtf8(" p<&>\"' \xF0\x9F\x8D\xB2 ");
	e.url = "https://bank.example/login"; e.notes = QString("one\r\ntwo\rthree\n\ttab") + QChar(1);
	const QByteArray id = f.add(e);
	const QByteArray first = f.save(&error);
	check(!first.isEmpty(), "saved " + error);
	kdbx::file back;
	check(back.open(first, k, &error), "and opened again " + error);
	const kdbx::entry got = back.find(id);
	check(got.title == "Bank" && got.login == "ann" && got.password == e.password && got.url == e.url, "with its entry, spaces and all");
	check(got.notes == "one\r\ntwo\rthree\n\ttab", "the line ends as they were, and nothing XML cannot hold");
	check(!first.contains("ann") && !first.contains("Bank"), "none of it in the clear");
	const QByteArray second = back.save(&error);
	check(second.mid(0, 400) != first.mid(0, 400) && second != first, "no two saves are alike");

	section("what does not open it");
	kdbx::key other;
	other.set_password("wrong");
	bool no = !back.open(first, other, &error);
	check(no && error.contains("wrong password"), error);
	check(back.find(id).title == "Bank", "a refusal leaves what was open");
	QByteArray hurt = first;
	hurt[20] = char(hurt[20] ^ 1);
	no = !back.open(hurt, k, &error);
	check(no && error.contains("damaged") && !error.contains("password"), "a changed header: " + error);
	no = !back.open("hello", k, &error);
	check(no && error.contains("not a KeePass"), error);
	{
		// The key is not worked out again for these, so there can be many.
		check(back.open(first, k, &error), "opened again");
		QRandomGenerator rng(0x6b646278);
		int opened = 0;
		for (int i = 0; i < 1500; ++i) {
			QByteArray b = first;
			switch (rng.bounded(4)) {
				case 0: b[int(rng.bounded(b.size()))] = char(rng.bounded(256)); break;
				case 1: b.truncate(int(rng.bounded(b.size()))); break;
				case 2: b.insert(int(rng.bounded(b.size())), QByteArray(int(rng.bounded(1, 60)), char(rng.bounded(256)))); break;
				default: b.remove(int(rng.bounded(b.size())), int(rng.bounded(1, 60))); break;
			}
			if (b == first)
				continue;
			opened += back.reopen(b, &error) && b.left(first.size()) != first;
		}
		check(opened == 0, "fifteen hundred damaged ones, none opened");
	}

	section("changes");
	check(back.reopen(first, &error), "the good one again");
	kdbx::entry now = back.find(id);
	now.password = "second";
	check(back.change(now) && back.find(id).password == "second", "a password changed");
	check(back.change(now), "and the same again is no change");
	kdbx::entry nobody = now;
	nobody.uuid = QByteArray(16, 'x');
	check(!back.change(nobody) && !back.remove(nobody.uuid), "one that is not there is refused");
	check(back.remove(id) && back.find(id).in_bin, "deleted, it is in the bin");
	check(back.remove(id) && back.find(id).uuid.isEmpty(), "deleted there, it is gone");
	check(!back.save(&error).isEmpty(), "and it still saves");

	{
		// OpenSSL's threads are shared, and two at once stood still for ever.
		int        good = 0;
		QThreadPool pool;
		QMutex     lock;
		const auto one = [&] {
			kdbx::file g;
			QString    why;
			const bool ok = g.open(first, k, &why);
			QMutexLocker hold(&lock);
			good += ok;
		};
		for (int i = 0; i < 4; ++i)
			pool.start(one);
		check(pool.waitForDone(120000) && good == 4, "four opened at once all open");
	}

	{
		// Version 3.1 with a protected attachment that is no text, password "pw".
		static const char fixture[] =
		  "A9mimmf7S7UBAAMAAhAAMcHy5r9xQ1C+WAUhavxa/wMEAAAAAAAEIAAfLmeDyVlC9FnnPYUafN76HXMJYlW0eaowz84PkM+rjgUg"
		  "AIPxMpIQMoLv49/bQVLtWFERA2ttnkEOTPl2a8yYU5jnBggA6AMAAAAAAAAHEADVrjwn15tMrKW4MZOWgEvmCCAAF2jNQEQepUZa"
		  "cx8dc/zOKVxHzF2fiKbAsRKYL2wGTIEJIAAK+ovrUCCb5P1p/fLlsLDO2IHV1P1EN5NFuAkWpk0zPwoEAAIAAAAABAANCg0KMzEt"
		  "HIOqMQXiwJ5E7NaMWoV7yWLGaJW/JAWIhKi9etGHsQOBs22pTgqhvqJLNegxu9Su7D9mtzB/IBETrw2Gtstm2WFtdqbve3ySE1ey"
		  "GgLn1hEkn2gjBNSl+xrCKLQ0KSDBSfDtt4C3UnaLpcDGX5T7DQ2tau98U/xHZppc02kGkwOawsZIdadz4edaNRxTEGfshzDWkkEn"
		  "2siEP3Q8qMC+HLlNz456KtQfeRmxs3EuWVGaQE7z4nMemUcBE7d5FTWhWn9kiSE/Gl1pREtIvtMhiU62+OFmwnM8AIf9fRg0GNE9"
		  "n22M980Cfig8Du2xbpIdZhfGjjUFW4oxVcUieMCmN/yqLGhigUoJoSp6s/5/p1zEQrCsSAD19CwulGbNn0flLbJujmApywUQdWVe"
		  "ABOx3FJZt8ywxg2VDtOdMQs4dXvcF9BFyuJZWIQzt+dnnTsVi7C+/PIUreY88f+9mTmEs6SWEheeMzFrVxCg+2Vu6CsGSfRgV3t6"
		  "zpCKcOllP0iui2U0NuGM1Eg6/ZSw0IIR/fNetwAOLWWv/fF7pjR1MeqgRh4hbig0orqqqXqT7lE5PfqOTChLyI+LGDiXw5ftBKWD"
		  "GxalCyfnJPvrzYGGRY4aBror35kuYnPvEQsfwdj71r+l2j961CNZxN8+FN1E1ozUqT5On8X5A19Q71ms7MXrVUSEVo3aOM+xDP/Y"
		  "iozk0K792XWJT9r1vews7WjHjBRnGYm/fY8JVX8t6FH2oEoYg+5NhUTT9kXyG7nRe4D/6uhqOB7Udzsh1+GuQypCCd/JgpcczhmA"
		  "pexdNyiwtVbAj56I2dZd+JDcJGtJ/AoQtuxjEZezMsyova29rc8tjTdO0mc6M3NxTKJT4RcjjuIAQNRTzzRpsEcN3iYZyGdpjCX3"
		  "k8uQ9GwsFaIgjmPTrPeYOdr2UFgfFADLvpxsSZNQdABJMjzBCeWgQuei1lVJMEsY4xnR8FY7QFResG5FkciOhRxUxys9qrNF/ESK"
		  "jJ9My+xpbcrj93ludJxCkMjzuJl2nbbUROeyaMLvEYsJvzkOxMP4N906a0Wb8HP0drHpf5PCo6Y/b4JZMK5JGQ+IaCmdowsWQtEF"
		  "HCaceValZns/Y/bGzWC/E/U6q8QlCzxeQFri1dNrZ3I8/pxzF88BgIdm++WWxCaIBmZwnvSpgB9n4/99BIDRd/hbhERLMdQ2KBUn"
		  "G3kLHxvz/oU8osBdNj9eJVKZdnVDz+PyjuY+//UzGvjSGdRdWYB4wGlguNiwnSChG+y5lMxset0TG6aElydEjf6VhmvVWkJZKk6w"
		  "GtYyK5xiCgqcFyIg2+MDWpHsI+vNfACKPtiXV7yBb05FmOasYLQNvw0aM7fAHnbwjf8MdBfW73WyKbNJDr1uZnQkMFTUVvXnh/ok"
		  "Z3TmWfjDv9ZgILOGEVg7oFIMkpM3mSkPQRb6lH0rECqfFe3dWrZyw4hPREcxrtBsBDjpZ961xAqjuCEOZkB9iortefeor9vIml4L"
		  "9Qn1ynW9sqPRMRNI8Cw+MQyv/csHW/LcEI1XNLRasX7FqDXuv20iGhUHQkQElNkikNx2n3AaLiD5ePbXsaHD9ss6Qr2ZJ5SS+Mh8"
		  "SXBaHASaXeH055kmqYFW7YakwBdGxeRac8C/0dWmSkRiHOxeqk3ynQ1M/0Rcj4yPypKB087fcbClvOFrFEkNwwdBiaW51onpDTTZ"
		  "N1qx/egDIvoDZLD1TN6nW1zafc35ZHOAtw2cBSI1ebSrx6nIJwVC5tJ2LbEcgMM2V4y/TokQeqy7vzXeR7Nmj90ky63M/EGsnuwR"
		  "BlquY5EFpojBZa1CbVZvGKwt4Sj2MLZ6J6Guv8Qq8olzh0m8OcsRpx/TpDjZOz1nW1UCgLCXlX2++Is7OMJlz20ec0wKFXlhL4cN"
		  "wHUBY+RBnVnanYF/DAXvCJjrrvg8vuOmlnS1h7JbgMZQXU/gKQ+VSY/er0SUZ2H0MHL9ek4r8rljwc7U23gF4+4X7QTt41hkliu0"
		  "R6RblTE9FGEmRYO3jl1R2yoXTSUSuf5rkE4j23j8AsHVBfbFojERtPYN8odnLManoR2ScU+qel7JHvdVKfeA8o7QDqFvX+xrjbp8"
		  "k6Rm+iK/L1WZRfJwp3w85e+XH/EfFzHCMBQHtdEnSBYABMVXaFudc57+86xT+LY1WbG6YnYlgeeckvxT8290+3LRAYkoY0NXbb3O"
		  "2OtM0Z/4X5RU/ylxoVOc6wOvbq3BC5Pj2h66vqzzqYVGVmyBdRLsfzR16dOJAg1a0l32wGy1GwU4AWZafGHHV8QRoRlQ31HHy3j/"
		  "pPhpyRE8QPimAsM+/qsh2lJCnORprzaB7vWqC2uZUdzdlat0TsWY5RfVAmepZt0vjgTncLMqK+9tbRUtXHLyZwXoiNx04kCHQoHl"
		  "jNCLkZiBE38quZytb8ASZ3m3Fk+HO5p2IxmtX2SxRt6PNBUsgYreRxDijfxerG0DQG9tir4zGTw9on3uEhouBF36A407QTqRpa2l"
		  "5Ee8GtUoZmKRPgmOOdIgj0Qp2yTJMSROpQ+ixRqVH3cg6sUu01CheSVq5MDNS6VuyjIIiEqiDzmtqioei2kTu40SKsbHYHFPzUcM"
		  "+uTWkAgRHSxdeTftTRiJ+pqUzzBtf8zbYzlMXFGqR9nT62vycHUJlZ4GJEbuaywUeWIv3pf8tT+r5LevUeZs";
		kdbx::key pw;
		pw.set_password("pw");
		const QByteArray blob = QByteArray::fromHex("ffd8ffe000104a4649460001fffe80");
		const auto       held = [](const kdbx::file &of) {
			const kdbx::element *meta = of.document()->child("Meta");
			return meta && meta->child("Binaries") ? meta->child("Binaries")->child("Binary")->bytes : QByteArray();
		};
		kdbx::file old;
		check(old.open(QByteArray::fromBase64(fixture), pw, &error) && held(old) == blob, "an old file's hidden attachment " + error);
		kdbx::entry any = old.entries().value(0);
		any.title = "renamed";
		old.change(any);
		const QByteArray out = old.save(&error);
		check(old.open(out, pw, &error) && held(old) == blob && old.find(any.uuid).title == "renamed", "is the same bytes after a save " + error);
	}

#ifdef HYDRA_HAVE_SODIUM
	{
		QRandomGenerator rng(0x73616c73);
		static const uchar nonce[8] = { 0xE8, 0x30, 0x09, 0x4B, 0x97, 0x20, 0x5D, 0x2A };
		int wrong = 0;
		for (int i = 0; i < 500; ++i) {
			QByteArray key(32, '\0'), theirs(64, '\0');
			rng.generate(key.begin(), key.end());
			const quint64 block = i % 2 ? rng.generate64() : quint64(i);
			crypto_stream_salsa20_xor_ic(reinterpret_cast<uchar *>(theirs.data()), reinterpret_cast<uchar *>(theirs.data()), 64,
			                             nonce, block, reinterpret_cast<const uchar *>(key.constData()));
			wrong += theirs != kdbx::salsa20(key, block);
		}
		check(wrong == 0, "Salsa20 is libsodium's, 500 times");
	}
#endif

	section("key files");
	const QByteArray raw(32, 'k');
	kdbx::key a, b, c, d;
	check(a.set_key_file(raw, &error) && b.set_key_file(raw.toHex(), &error) && a.composite() == b.composite(),
	      "32 bytes, or 64 digits, are the key itself");
	check(c.set_key_file("<?xml version=\"1.0\"?><KeyFile><Meta><Version>1.00</Version></Meta><Key><Data>" +
	                     raw.toBase64() + "</Data></Key></KeyFile>", &error) && c.composite() == a.composite(), "KeePass's own");
	check(!d.set_key_file("<KeyFile><Meta><Version>2.0</Version></Meta><Key><Data Hash=\"00000000\">" + raw.toHex() +
	                      "</Data></Key></KeyFile>", &error), error);
	check(d.set_key_file("a picture, say", &error) && d.composite() != a.composite(), "and any other file, by its hash");
}

static void whose() {
	section("which page an entry is for");
	const auto is = [](const char *entry, const char *page) { return kdbx::is_for(entry, page) != kdbx::whose::nobodys; };
	check(is("https://bank.example/login?x=1", "https://bank.example"), "its own host");
	check(is("bank.example", "https://bank.example") && !is("bank.example", "http://bank.example"), "with no scheme, the secure one");
	check(kdbx::is_for("https://blogs.example", "https://evil.blogs.example") == kdbx::whose::under &&
	      kdbx::is_for("https://bank.example", "https://www.bank.example") == kdbx::whose::itself, "one under it, told apart, and www is the same");
	check(!is("https://my.bank.example", "https://bank.example") && !is("https://bank.example", "https://notbank.example") &&
	      !is("https://bank.example", "https://bank.example.evil.example"), "not one above, beside or pretending");
	check(!is("https://bank.example", "http://bank.example"), "not the plain twin of a secure one");
	check(!is("https://bank.example:8443", "https://bank.example") && is("http://127.0.0.1:9931", "http://127.0.0.1:9931") &&
	      !is("http://127.0.0.1", "http://127.0.0.1:81") && is("https://bank.example:443/", "https://bank.example"),
	      "and the same port, said or not");
	check(!is("com", "https://shop.com") && !is("", "https://bank.example") && !is("not a url", "https://bank.example"),
	      "one word is not every site under it, and nothing is for none");
}

static void the_vault(const QString &dir) {
	section("the vault");
	const QString path = dir + "/mine.kdbx";
	vault v;
	QString said;
	bool    ok = false, done = false;
	const auto answer = [&](bool good, const QString &why) { ok = good; said = why; done = true; };
	const auto settled = [&v] { return v.now() != vault::state::busy; };
	const auto wait = [&] { const bool in_time = wait_for([&] { return done; }); done = false; return in_time && ok; };
	v.create(path, word, {});
	check(wait_for(settled) && v.is_open(), "a new file " + v.last_error());
	check(QFileInfo(path).permissions() == (QFile::ReadOwner | QFile::WriteOwner | QFile::ReadUser | QFile::WriteUser),
	      "that nobody else can read");
	kdbx::entry e;
	e.title = "Bank"; e.login = "ann"; e.password = "one"; e.url = "https://bank.example";
	v.add(e, answer);
	check(wait() && v.entries().size() == 1, "one added " + said);
	check(v.entries().first().password.isEmpty(), "the list holds no password");
	QString pw;
	v.password(v.entries().first().uuid, [&pw](const QString &p) { pw = p; });
	check(wait_for([&pw] { return !pw.isEmpty(); }) && pw == "one", "which is had by asking");

	// Another program, with the file open here.
	{
		kdbx::file other;
		kdbx::key  k;
		k.set_password(word);
		QString error;
		other.open(bytes_of(path), k, &error);
		kdbx::entry theirs;
		theirs.title = "Theirs"; theirs.password = "x";
		other.add(theirs);
		check(put(path, other.save(&error)), "another program adds one");
	}
	const QByteArray before = bytes_of(path);
	kdbx::entry was = titled(v.entries(), "Bank");
	e = was;
	e.login = "ann2";
	e.password.clear();
	v.change(was, e, answer);
	check(wait() && v.entries().size() == 2 && titled(v.entries(), "Bank").login == "ann2" &&
	      !titled(v.entries(), "Theirs").uuid.isEmpty(), "a change here keeps it " + said);
	check(bytes_of(dir + "/mine.old.kdbx") == before, "and the file as it was is beside it");
	pw.clear();
	v.password(e.uuid, [&pw](const QString &p) { pw = p; });
	check(wait_for([&pw] { return !pw.isEmpty(); }) && pw == "one", "a password left alone is the same");

	// Another program, again: in the entry being edited, then in the middle of
	// a save.
	const auto theirs = [&](const std::function<void(kdbx::entry &)> &what) {
		kdbx::file other;
		kdbx::key  k;
		k.set_password(word);
		QString error;
		other.open(bytes_of(path), k, &error);
		kdbx::entry x = other.find(e.uuid);
		what(x);
		other.change(x);
		return other.save(&error);
	};
	was = titled(v.entries(), "Bank");
	check(put(path, theirs([](kdbx::entry &x) { x.notes = "their note"; })), "another program writes a note");
	e = was;
	e.title = "Bank 2";
	v.change(was, e, answer);
	check(wait() && titled(v.entries(), "Bank 2").notes == "their note", "the name changed here leaves it " + said);
	was = titled(v.entries(), "Bank 2");
	check(put(path, theirs([](kdbx::entry &x) { x.login = "theirs"; })), "and a login");
	e = was;
	e.login = "ours";
	v.change(was, e, answer);
	const bool no = !wait();
	check(no && said.contains("same part"), "which changed in both is written by neither: " + said);
	kdbx::entry third;
	third.title = "Third"; third.password = "3";
	{
		// Over the file itself and in two halves, as a program that takes no
		// care: what is there when Hydra looks does not open.
		const QByteArray whole = theirs([](kdbx::entry &x) { x.notes = "in two halves"; });
		QFile half(path);
		check(half.open(QIODevice::WriteOnly) && half.write(whole.left(700)) == 700 && half.flush(), "half of a file is there");
		v.add(third, answer);
		QThread::msleep(400);
		half.write(whole.mid(700));
	}
	check(wait() && titled(v.entries(), "Bank 2").notes == "in two halves" && !titled(v.entries(), "Third").uuid.isEmpty(),
	      "looked at again, and nothing lost " + said);
	{
		// And in the middle of a save, which at the full price takes a while:
		// the other program's file replaces the one this save began from.
		kdbx::cheap_for_test(false);
		const QString slow = dir + "/slow.kdbx";
		kdbx::key     k;
		k.set_password(word);
		QString       error;
		kdbx::file    other = kdbx::file::create(k, "Slow", &error);
		kdbx::cheap_for_test(true);
		put(slow, other.save(&error));
		kdbx::entry one;
		one.title = "One"; one.password = "1";
		other.add(one);
		const QByteArray meanwhile = other.save(&error);
		vault w;
		w.open(slow, word, {});
		wait_for([&w] { return w.now() != vault::state::busy; });
		w.add(third, answer);
		QThread::msleep(30);
		put(slow, meanwhile);
		check(wait() && !titled(w.entries(), "One").uuid.isEmpty() && !titled(w.entries(), "Third").uuid.isEmpty(),
		      "written in the middle of a save, both are there " + said);
	}

	QFile::setPermissions(dir, QFile::ReadOwner | QFile::ExeOwner);
	v.add(third, answer);
	QThread::msleep(5);
	v.lock();
	check(wait_for([&] { return done; }) && !ok && !said.isEmpty(), "locked during a save that fails, it is said all the same");
	done = false;
	v.open(path, word, {});
	wait_for(settled);
	const QByteArray kept = bytes_of(path);
	v.remove(e.uuid, answer);
	check((!wait() && !said.isEmpty() && bytes_of(path) == kept && !titled(v.entries(), "Bank 2").in_bin) || ::geteuid() == 0,
	      "a file that cannot be written: " + said);
	QFile::setPermissions(dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	v.remove(e.uuid, answer);
	check(wait() && titled(v.entries(), "Bank 2").in_bin, "and now it can");

	v.lock();
	check(v.entries().isEmpty() && !v.is_open(), "locked, nothing is left");
	v.add(e, answer);
	check(!wait() && !said.isEmpty(), "nor taken: " + said);
	v.open(path, "wrong", {});
	check(wait_for(settled) && !v.is_open() && v.last_error().contains("wrong password"), v.last_error());
	v.create(path, word, {});
	check(wait_for(settled) && !v.is_open() && bytes_of(path).size() > 0, "a new one never takes another's place: " + v.last_error());
	v.open(path, word, {});
	v.lock();
	QCoreApplication::processEvents();
	check(!wait_for([&v] { return v.is_open(); }, 4000), "locked while it opens, it does not open");
	const QString p1 = vault::new_password(), p2 = vault::new_password();
	check(p1.size() == 20 && p1 != p2, "a password made");
}

static void a_page(const QString &dir) {
	section("a page's login");
	vault v;
	v.create(dir + "/page.kdbx", word, {});
	wait_for([&v] { return v.now() != vault::state::busy; });
	policy_engine       policy;
	autofill_controller c(nullptr, &policy);
	c.set_vault(&v);
	QString filled, refused, offered, saved, where;
	int     unlocks = 0;
	bool    saved_ok = false;
	QStringList choice;
	QObject::connect(&c, &autofill_controller::credentials_ready, &c, [&](const QString &j) { filled = j; });
	QObject::connect(&c, &autofill_controller::refused, &c, [&](const QString &w) { refused = w; });
	QObject::connect(&c, &autofill_controller::save_offered, &c, [&](const QString &l, const QString &, const QString &w) { offered = l; where = w; });
	QObject::connect(&c, &autofill_controller::save_finished, &c, [&](bool ok, const QString &m) { saved_ok = ok; saved = m; });
	QObject::connect(&c, &autofill_controller::choice_needed, &c, [&](const QStringList &l) { choice = l; });
	QObject::connect(&c, &autofill_controller::unlock_wanted, &c, [&] { ++unlocks; });
	const QString at = "https://shop.example";
	const auto ask = [&] {
		filled.clear(); refused.clear(); choice.clear();
		c.request_credentials(c.page_origin());
		wait_for([&] { return !filled.isEmpty() || !refused.isEmpty() || !choice.isEmpty(); }, 20000);
		return QJsonDocument::fromJson(filled.toUtf8()).array().at(0).toObject().value("password").toString();
	};
	const auto keep = [&](const QString &login, const QString &password) {
		offered.clear(); saved.clear();
		c.offer_to_save(at, login, password);
		if (offered.isEmpty())
			return false;
		c.confirm_save(true);
		wait_for([&] { return !saved.isEmpty(); });
		return saved_ok;
	};
	c.set_page_origin(at);
	ask();
	check(refused.contains("No credentials"), "an empty file: " + refused);
	check(keep("ann", "first") && saved.contains("page.kdbx") && v.entries().size() == 1, saved);
	check(ask() == "first", "and it is filled");
	check(!keep("ann", "first"), "what is kept already is not offered");
	check(keep("ann", "second") && v.entries().size() == 1 && ask() == "second", "a new password changes the entry and adds none");
	check(keep("bob", "third") && v.entries().size() == 2, "another login is another entry");
	ask();
	check(choice.size() == 2 && filled.isEmpty(), "two, and a person is asked which");
	c.set_page_origin("https://blog.shop.example");
	ask();
	check(filled.isEmpty() && choice.isEmpty() && refused.contains("Press the key"), "a page under it gets nothing by itself: " + refused);
	c.fill_for_person();
	check(wait_for([&] { return !choice.isEmpty(); }, 20000), "and is asked about when the key is pressed");
	c.set_page_origin("https://other.example");
	ask();
	check(filled.isEmpty() && refused.contains("No credentials"), "another site gets none of it");
	c.set_page_origin("http://shop.example");
	ask();
	check(filled.isEmpty() && refused.contains("HTTPS"), "nor the site's plain twin: " + refused);
	c.set_page_origin(at);
	v.lock();
	ask();
	check(filled.isEmpty() && !refused.isEmpty(), "nor anybody once it is locked: " + refused);
	offered.clear(); saved.clear();
	c.offer_to_save(at, "cat", "nowhere else");
	check(offered == "cat" && where == "page.kdbx", "a login typed then is still offered, to " + where);
	c.confirm_save(true);
	check(unlocks == 1 && !saved_ok, "and waits for the file: " + saved);
	saved.clear();
	v.open(dir + "/page.kdbx", word, {});
	check(wait_for([&] { return !saved.isEmpty(); }) && saved_ok && !titled(v.entries(), "shop.example").uuid.isEmpty() &&
	      v.entries().size() == 3, "opened, it is saved: " + saved);
	{
		// Hidden from browsers in KeePassXC, by the entry's own setting.
		kdbx::file f;
		kdbx::key  k;
		k.set_password(word);
		QString error;
		f.open(bytes_of(dir + "/page.kdbx"), k, &error);
		kdbx::element *top = f.document()->child("Root")->child("Group");
		for (const auto &e : top->children)
			if (e->name == "Entry") {
				kdbx::element *item = e->made("CustomData")->made("Item");
				item->made("Key")->text   = "BrowserHideEntry";
				item->made("Value")->text = "true";
			}
		put(dir + "/page.kdbx", f.save(&error));
		c.set_page_origin(at);
		ask();
		check(filled.isEmpty() && choice.isEmpty() && refused.contains("No credentials"), "what is hidden from browsers is, from this one " + error);
	}
}

static void keepassxc(const QString &dir) {
	section("KeePassXC's word for it");
	if (QStandardPaths::findExecutable("keepassxc-cli").isEmpty()) {
		std::printf("  skip  no keepassxc-cli here\n");
		return;
	}
	kdbx::key k;
	k.set_password(word);
	QString error;
	const QString ours = dir + "/ours.kdbx", theirs = dir + "/theirs.kdbx";
	kdbx::file f = kdbx::file::create(k, "Ours", &error);
	kdbx::entry e;
	e.title = QString::fromUtf8("B\xC3\xA5t"); e.login = "ann"; e.password = QString::fromUtf8(" <&> \xF0\x9F\x8D\xB2 "); e.url = "https://a.example";
	f.add(e);
	put(ours, f.save(&error));
	check(cli({ "show", "-q", "-s", "-a", "Password", ours, e.title }).chopped(1) == e.password, "it reads a file made here");

	cli({ "db-create", "-q", "-p", theirs }, { word, word });
	cli({ "add", "-q", "-u", "carl", "--url", "https://c.example", "-p", theirs, "first" }, { word, "pw1", "pw1" });
	cli({ "add", "-q", "-u", "dave", "-p", theirs, "second" }, { word, "pw2", "pw2" });
	put(dir + "/note.txt", "an attachment\n");
	cli({ "attachment-import", "-q", theirs, "first", "note.txt", dir + "/note.txt" });
	check(f.open(bytes_of(theirs), k, &error) && f.entries().size() == 2 && titled(f.entries(), "first").password == "pw1",
	      "a file it made opens here: " + f.about() + error);
	kdbx::entry first = titled(f.entries(), "first");
	first.password = "changed";
	check(f.change(first) && f.remove(titled(f.entries(), "second").uuid) && !f.add(e).isEmpty() &&
	      put(theirs, f.save(&error)), "changed, deleted, added and saved " + error);
	check(cli({ "show", "-q", "-s", "-a", "Password", theirs, "first" }).trimmed() == "changed", "it has the change");
	check(cli({ "ls", "-q", "Recycle Bin", theirs }).isNull() || cli({ "ls", "-q", "-R", "-f", theirs }).contains("Recycle Bin/second"),
	      "the deleted one in its bin");
	check(cli({ "attachment-export", "-q", "--stdout", theirs, "first", "note.txt" }) == "an attachment\n", "and the attachment nobody touched");
	const QString xml = cli({ "export", "-q", "-f", "xml", theirs });
	check(xml.contains("<History>") && xml.contains("pw1"), "the old password is in its history");
	cli({ "edit", "-q", "-u", "carl2", theirs, "first" });
	check(f.reopen(bytes_of(theirs), &error) && titled(f.entries(), "first").login == "carl2" && f.entries().size() == 3,
	      "what it writes after us opens here " + error);
}

// What Android's picker gives is an address, "content:...", and here that is a
// file's name as well as any: the same way through, without the system's faults.
static void a_document(const QString &dir) {
	section("a document, which is written into");
	const QString was = QDir::currentPath();
	QDir::setCurrent(dir);
	QDir().mkpath(dir + "/data");
	data_dirs::redirect(dir + "/data", dir + "/cache");
	const QString doc = "content:mine";
	const auto put_there = [&doc](const QByteArray &bytes) {
		QFile f(doc);
		return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
	};
	check(put_there({}), "the picker makes it, empty");
	QString said, why;
	bool    ok = false, done = false;
	const auto answer = [&](bool good, const QString &w) { ok = good; said = w; done = true; };
	const auto wait   = [&] { const bool in_time = wait_for([&] { return done; }); done = false; return in_time && ok; };
	const auto kept   = [&dir] { return QDir(dir + "/data").entryList({ "vault-before-*.kdbx" }, QDir::Files); };
	kdbx::entry e;
	e.title = "First"; e.password = "one";
	{
		vault v;
		v.create(doc, word, {});
		check(wait_for([&v] { return v.now() != vault::state::busy; }) && v.is_open(), "a new one " + v.last_error());
		v.add(e, answer);
		check(wait(), "one entry " + said);
		e.title = "Second";
		v.add(e, answer);
		check(wait() && kept().size() == 1, "and another, the one before kept " + said);
	}
	const QByteArray all = bytes_of(doc);
	check(put_there(all.left(all.size() / 2)), "cut off in the middle of a write");
	vault v;
	const auto settled = [&v] { return v.now() != vault::state::busy; };
	v.open(doc, word, {});
	check(wait_for(settled) && !v.is_open() && v.has_earlier(), "it does not open, and there is a copy: " + v.last_error());
	check(!v.save_earlier(doc, &why), "which does not go over it: " + why);
	const QString out = dir + "/earlier.kdbx";
	check(v.save_earlier(out, &why), "and is saved elsewhere " + why);
	v.open(out, word, {});
	check(wait_for(settled) && v.is_open() && !v.has_earlier() && v.entries().size() == 1 &&
	      v.entries().first().title == "First", "where it opens, with what was there before the last change");
	// A new one in its place must not take the last copy there is.
	check(put_there({}), "emptied");
	v.create(doc, "another", {});
	check(wait_for(settled) && v.is_open(), "and made anew " + v.last_error());
	v.add(e, answer);
	check(wait(), "with an entry " + said);
	v.add(e, answer);
	check(wait() && kept().size() == 2, "and another " + said);
	bool there = false;
	for (const QString &name : kept()) {
		kdbx::file f;
		kdbx::key  k;
		k.set_password(word);
		QString    error;
		there = there || (f.open(bytes_of(dir + "/data/" + name), k, &error) && f.entries().size() == 1);
	}
	check(there, "the old one's copy is there still");
	v.lock();
	data_dirs::redirect({}, {});
	QDir::setCurrent(was);
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication app(argc, argv);
	whose();
	if (!kdbx::supported()) {
		std::printf("  skip  this build cannot open a KeePass file\n\n%d passed, %d failed\n", g_pass, g_fail);
		return g_fail ? 1 : 0;
	}
	QTemporaryDir dir;
	the_format();   // at the full price
	kdbx::cheap_for_test(true);
	the_vault(dir.path());
	a_document(dir.path());
	a_page(dir.path());
	keepassxc(dir.path());
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
