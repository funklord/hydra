// The link to a phone (phone_link.h): what is a number, whose key an offer
// carries, and -- with hydra-link built -- a whole pairing and a call, this
// suite playing the phone over loopback.
#include "phone_link.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// `f` until it is true or the time is up, and never again once it was.
template <typename F> static bool until(int ms, F f) {
	QElapsedTimer t;
	t.start();
	while (!f()) {
		if (t.elapsed() >= ms)
			return false;
		QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		QThread::msleep(5);
	}
	return true;
}

static QString number(const char *tel) { return phone_link::number_of(QUrl(QString::fromLatin1(tel))); }

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication app(argc, argv);
	app.setOrganizationName("hydra-test");
	app.setApplicationName("test_phone_link");
	QTemporaryDir dir;
	QSettings::setDefaultFormat(QSettings::IniFormat);
	QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

	section("what is a number to call");
	check(number("tel:+46-8-123 45 67") == "+4681234567", "separators go and the plus stays");
	check(number("tel:(08)%20123.45.67;ext=12") == "081234567", "an extension is left behind");
	check(number("TEL:112") == "112", "whatever the scheme's case");
	check(number("tel:**21*0900123%23").isEmpty(), "a code that forwards calls is none");
	check(number("tel:*%2306%23").isEmpty(), "nor any other of the network's codes");
	check(number("tel:0900FLOWERS").isEmpty() && number("tel:12").isEmpty() &&
	          number("tel:123456789012345678901").isEmpty() && number("tel:46+8123").isEmpty(),
	      "nor letters, too few digits, too many, or a plus inside");
	check(number("https://example.com/0812345").isEmpty(), "nor another kind of address");

	section("whose key an offer carries");
	check(phone_link::key_in("FZI1:" + QString(52, 'A')) == QString(64, '0'), "32 bytes as 64 digits");
	check(phone_link::key_in("FZI1:74" + QString(50, 'A')).startsWith("ff00"), "in the order they stand");
	check(phone_link::key_in("FZI1:AAAA").isEmpty() && phone_link::key_in("XXXX" + QString(60, 'A')).isEmpty() &&
	          phone_link::key_in("FZI1:" + QString(52, '1')).isEmpty(),
	      "too short, another thing, or not its alphabet is none");

	const QString helper = qEnvironmentVariable("HYDRA_LINK");
	if (helper.isEmpty() || !QFileInfo(helper).isExecutable()) {
		std::printf("\n  SKIPPED: pairing and a call -- no hydra-link (HYDRA_LINK), so the link itself was NOT tested\n");
	} else {
		section("a phone paired and asked");
		const QString store = dir.filePath("phone"), port = QString::number(27000 + QCoreApplication::applicationPid() % 900);
		QDir().mkpath(store);
		check(QProcess::execute(helper, { "--fuzznet-dir=" + store, "--new-root" }) == 0, "the phone makes its keys");
		QProcess phone;
		phone.setStandardErrorFile(QProcess::nullDevice());
		phone.start(helper, { "--fuzznet-dir=" + store, "--socket=" + store + "/s", "--udp-port=" + port,
		                      "--fuzznet-service=1", "--fuzznet-product=6" });
		phone_link at_phone(store, QString());
		const auto tell = [](phone_link &l, const QString &line) {
			QString got;
			until(10000, [&] {
				bool answered = false;
				l.ask(line, [&](const QString &a) { got = a; answered = true; }, 2000);
				until(3000, [&] { return answered; });
				if (got.isEmpty())
					QThread::msleep(100);
				return !got.isEmpty();
			});
			return got;
		};
		check(tell(at_phone, "set setting host host/name A%20phone") == "ok", "it is told its name");
		check(tell(at_phone, "set setting host net/address 127.0.0.1 " + port) == "ok", "and where it is");

		phone_link desk(dir.filePath("link"), helper);
		QString last, shown_key, asking, joined;
		bool trouble = false;
		QList<phone_link::found_phone> phones;
		bool looked = false;
		QObject::connect(&desk, &phone_link::said, [&](const QString &t, bool bad) { last = t; trouble = bad; });
		QObject::connect(&desk, &phone_link::own_fingerprint, [&](const QString &f) { shown_key = f; });
		QObject::connect(&desk, &phone_link::found, [&](const QList<phone_link::found_phone> &p) { phones = p; looked = true; });
		QObject::connect(&desk, &phone_link::joined, [&](const QString &n) { joined = n; });
		QObject::connect(&at_phone, &phone_link::waiting, [&](const QStringList &k) { if (!k.isEmpty()) asking = k.first(); });
		desk.start();
		check(tell(desk, "set setting host net/discovery 127.0.0.1") == "ok", "the desktop looks on loopback alone");
		desk.look();
		check(until(15000, [&] { return looked; }) && phones.isEmpty(), "a phone that has not offered is not found");
		looked = false;
		at_phone.offer();
		until(1500, [] { return false; });
		desk.look();
		check(until(15000, [&] { return looked; }) && phones.size() == 1 && phones.at(0).name == "A phone",
		      "one that has is, by its name");
		if (phones.size() == 1) {
			desk.join(phones.at(0));
			check(until(15000, [&] { return !asking.isEmpty(); }) && asking.startsWith(shown_key) && shown_key.size() == 16,
			      "the phone is asked, about the key the desktop shows");
			until(3000, [] { return false; });
			check(joined.isEmpty() && !desk.paired(), "and nothing is paired before it says yes");
			at_phone.let_in(asking);
			check(until(40000, [&] { return !joined.isEmpty(); }) && desk.paired() && desk.phone_name() == "A phone",
			      "let in, it is paired");
			check(!QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra").value("phoneLink/host").toString().isEmpty(),
			      "in Hydra's own settings file");
			phone.readAllStandardOutput();
			desk.dial("+4681234567");
			check(until(20000, [&] { return last.contains("Tap Call"); }) && !trouble, "a number reaches it: " + last);
			until(500, [] { return false; });
			check(phone.readAllStandardOutput() == "dial +4681234567\n", "and it is told that number, once");
			phone.terminate();
			phone.waitForFinished(5000);
			desk.dial("+4681234567");
			check(until(60000, [&] { return trouble; }) && last.contains("does not answer"), "a phone that is off is said: " + last);
			// Two clicked while it is off, and then it comes on: the older one,
			// tried again, must not be what the phone ends up asking about.
			desk.dial("+46111111");
			until(300, [] { return false; });
			desk.dial("+46222222");
			// Past the call to it that hydra-link itself still has under way.
			until(8000, [] { return false; });
			QProcess again;
			again.setStandardErrorFile(QProcess::nullDevice());
			again.start(helper, { "--fuzznet-dir=" + store, "--socket=" + store + "/s", "--udp-port=" + port,
			                      "--fuzznet-service=1", "--fuzznet-product=6" });
			until(45000, [&] { return last.contains("Tap Call"); });
			until(9000, [] { return false; });
			const QByteArray told = again.readAllStandardOutput();
			check(told.contains("dial +46222222\n") && !told.contains("+46111111"),
			      "two clicked while it was off: it is told the last, and only that: " + QString::fromUtf8(told).simplified());
			again.terminate();
			again.waitForFinished(5000);
			desk.dial("+46333333");
			desk.forget();
			until(2500, [] { return false; });
			check(!desk.paired() && !QFileInfo::exists(dir.filePath("link")), "forgotten, its keys are gone too");
		}
		phone.closeWriteChannel();
		phone.waitForFinished(3000);
	}
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
