// What a site app's hidden page costs in memory, and what each lever saves,
// on the real Facebook, read-only, on a COPY of a logged-in profile
// (project.md, *Site apps*, #site-app-memory). The holder lent their profile
// read-only for the site apps on 2026-12-02/03, and asked for the memory to
// be cut.
//
//   HYDRA_LIVE_OK=1 HYDRA_MEM_VARIANT=feed ./try_site_memory_live
//
// **One variant per process**, so each starts from nothing and none
// inherits another's caches. Variants:
//
//   blank         an empty view: the engine's fixed cost
//   feed-nodiet   the feed app with images, fonts and media allowed
//   feed          the feed app as built
//   feed-small    as built, the hidden page laid out at 900x1000
//   feed-discard  as built, then the page discarded, then brought back
//   messenger     the Messenger app as built (list only; opens nothing)
//
// **Measured as PSS, by process kind.** Resident memory summed over the
// engine's processes counts every shared page once per process -- the
// 2.4-2.8 GB the feed run printed did -- so this reads each process's
// smaps_rollup and sums proportional shares, split into browser (this
// process), renderer, GPU and the rest.
//
// **What it does to the account: loads the site app's own address and
// scrolls it**, as the app does. Prints numbers only.
//
// Refuses without HYDRA_LIVE_OK=1, and needs the profile copy at
//   ~/.qttest/share/try_site_memory_live/QtWebEngine/hydra
#include "feed_app.h"
#include "message_store.h"
#include "messenger_app.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QMap>
#include <QStandardPaths>
#include <QTimer>
#include <QWidget>
#include <cstdio>
#include <functional>
#include <memory>
#include <malloc.h>
#include <unistd.h>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}
static bool wait_for(const std::function<bool()> &done, int ms) {
	for (int waited = 0; waited < ms; waited += 250) {
		if (done())
			return true;
		spin(250);
	}
	return done();
}

static qint64 pss_kib(int pid) {
	QFile f(QStringLiteral("/proc/%1/smaps_rollup").arg(pid));
	if (!f.open(QIODevice::ReadOnly))
		return 0;
	for (const QByteArray &line : f.readAll().split('\n'))
		if (line.startsWith("Pss:"))
			return line.mid(4).trimmed().split(' ').value(0).toLongLong();
	return 0;
}

static QString kind_of(int pid) {
	QFile f(QStringLiteral("/proc/%1/cmdline").arg(pid));
	if (!f.open(QIODevice::ReadOnly))
		return QStringLiteral("other");
	const QByteArray c = f.readAll();
	for (const char *k : { "renderer", "gpu-process", "utility", "zygote" })
		if (c.contains(QByteArray("--type=") + k))
			return QString::fromLatin1(k);
	return QStringLiteral("other");
}

// This process and every descendant, PSS by kind, in MiB.
static QMap<QString, double> measure() {
	QHash<int, int> parent;
	for (const QString &d : QDir("/proc").entryList(QDir::Dirs)) {
		bool num = false;
		const int pid = d.toInt(&num);
		if (!num)
			continue;
		QFile st(QStringLiteral("/proc/%1/status").arg(pid));
		if (!st.open(QIODevice::ReadOnly))
			continue;
		for (const QByteArray &line : st.readAll().split('\n'))
			if (line.startsWith("PPid:"))
				parent.insert(pid, line.mid(5).trimmed().toInt());
	}
	const int me = int(::getpid());
	QMap<QString, double> out;
	out[QStringLiteral("browser")] = pss_kib(me) / 1024.0;
	for (auto it = parent.cbegin(); it != parent.cend(); ++it) {
		int p = it.value(), hops = 0;
		while (p > 1 && p != me && hops++ < 16)
			p = parent.value(p, 0);
		if (p == me) {
			if (kind_of(it.key()) == QLatin1String("renderer"))
				out[QStringLiteral("one renderer %1").arg(it.key())] = pss_kib(it.key()) / 1024.0;
			out[kind_of(it.key())] += pss_kib(it.key()) / 1024.0;
			out[QStringLiteral("count ") + kind_of(it.key())] += 1;
		}
	}
	double total = 0;
	for (auto it = out.cbegin(); it != out.cend(); ++it)
		if (!it.key().startsWith(QLatin1String("count")) && !it.key().startsWith(QLatin1String("one ")))
			total += it.value();
	out[QStringLiteral("total")] = total;
	return out;
}

static void print(const char *when, const QMap<QString, double> &m) {
	std::printf("  %-8s total %6.0f MiB = browser %4.0f + renderer %5.0f (x%.0f) + gpu %4.0f + "
	            "utility %4.0f (x%.0f) + zygote %3.0f + other %3.0f\n",
	            when, m.value("total"), m.value("browser"), m.value("renderer"),
	            m.value("count renderer"), m.value("gpu-process"), m.value("utility"),
	            m.value("count utility"), m.value("zygote"), m.value("other"));
	for (auto it = m.cbegin(); it != m.cend(); ++it)
		if (it.key().startsWith(QLatin1String("one renderer")))
			std::printf("           a renderer: %.0f MiB\n", it.value());
}

// The page's own view of itself: JS heap and DOM size, from its world.
static QString page_size(web_view_backend *v) {
	auto a = std::make_shared<QString>();
	v->run_page_probe(QStringLiteral(
	  "(function(){var m=performance.memory||{};"
	  "return 'js heap '+Math.round((m.usedJSHeapSize||0)/1048576)+' MiB used of '+"
	  "Math.round((m.totalJSHeapSize||0)/1048576)+', DOM nodes '+"
	  "document.getElementsByTagName('*').length;})()"),
	  [a](const QString &r) { *a = r; });
	wait_for([a] { return !a->isEmpty(); }, 10000);
	return *a;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (qgetenv("HYDRA_LIVE_OK") != "1") {
		std::printf("refusing: set HYDRA_LIVE_OK=1 -- this reads a real account\n");
		return 2;
	}
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	const QString profile = QDir(QStandardPaths::writableLocation(
	                           QStandardPaths::AppDataLocation)).filePath("QtWebEngine/hydra");
	if (!QFile::exists(profile + "/Cookies")) {
		std::printf("no profile copy at %s\n", qPrintable(profile));
		return 2;
	}
	const QString variant = QString::fromLocal8Bit(qgetenv("HYDRA_MEM_VARIANT"));

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	message_store       store;

	if (variant == "blank") {
		QWidget holder;
		holder.setAttribute(Qt::WA_DontShowOnScreen);
		holder.resize(1400, 2400);
		web_view_backend *v = factory.create_view(&holder);
		v->widget()->resize(holder.size());
		holder.show();
		v->load(QUrl("about:blank"));
		spin(15000);
		std::printf("== blank ==\n");
		print("loaded", measure());
		return 0;
	}

	std::unique_ptr<site_app> site;
	if (variant.startsWith("feed"))
		site = std::make_unique<feed_app>(&store);
	else if (variant == "messenger")
		site = std::make_unique<messenger_app>(&store);
	else {
		std::printf("unknown variant '%s'\n", qPrintable(variant));
		return 2;
	}
	site_app_host host(&factory, site.get());
	host.start();
	if (variant == "feed-nodiet")
		host.view()->set_resource_diet(0);
	if (variant == "feed-small") {
		host.view()->widget()->parentWidget()->resize(900, 1000);
		host.view()->widget()->resize(900, 1000);
	}
	const bool up = wait_for([&] { return host.current() == site_app_host::state::reading; }, 60000);
	if (!up) {
		std::printf("no load (state %d)\n", int(host.current()));
		return 1;
	}
	spin(15000);
	if (variant.startsWith("feed"))
		for (int i = 0; i < 4; ++i) {
			host.command("more");
			spin(5000);
		}
	int stories = 0;
	for (const QString &s : feed_app::sources())
		stories += int(store.lines("feed", s).size());
	std::printf("== %s: %d stories, %d conversations ==\n", qPrintable(variant), stories,
	            int(store.threads("messenger").size()));
	std::printf("  page: %s\n", qPrintable(page_size(host.view())));
	{
		auto f = std::make_shared<QString>();
		host.view()->run_page_probe(QStringLiteral(
		  "(function(){var o={};var fs=document.querySelectorAll('iframe');"
		  "for(var i=0;i<fs.length;i++){var h='';try{h=new URL(fs[i].src,location.href).host;}catch(e){}"
		  "o[h||'(none)']=(o[h||'(none)']||0)+1;}return JSON.stringify(o)+' workers? sw '+"
		  "(navigator.serviceWorker&&navigator.serviceWorker.controller?'yes':'no');})()"),
		  [f](const QString &r) { *f = r; });
		wait_for([f] { return !f->isEmpty(); }, 10000);
		// Hosts only: whose frames they are, no path or id.
		std::printf("  iframes by host: %s\n", qPrintable(*f));
	}
	print("awake", measure());
	if (variant == "feed-discard") {
		host.view()->set_discarded(true);
		spin(10000);
		std::printf("  discarded: %s\n", host.view()->discarded() ? "yes" : "no");
		print("discard", measure());
		QElapsedTimer back;
		back.start();
		bool loaded = false;
		QObject::connect(host.view(), &web_view_backend::load_finished, [&loaded](bool) {
			loaded = true;
		});
		host.command("scan");   // wakes the page, as any command does
		host.view()->set_background_active(true);
		wait_for([&] { return loaded; }, 60000);
		std::printf("  back: %s in %.1f s, state %d\n", loaded ? "loaded" : "not loaded",
		            back.elapsed() / 1000.0, int(host.current()));
		spin(10000);
		print("back", measure());
	}
	spin(site_app_host::k_idle_ms + 15000);
	std::printf("  asleep: %s\n", host.awake() ? "no" : "yes");
	print("asleep", measure());
	if (variant == "feed") {
		// As built: the page goes a minute after the last command.
		const bool gone = wait_for([&] { return host.view()->discarded(); },
		                           feed_app::k_discard_ms + 20000);
		spin(5000);
		std::printf("  idle a minute: %s\n", gone ? "discarded" : "still there");
		print("idle", measure());
		int before = 0;
		for (const QString &s : feed_app::sources())
			before += int(store.lines("feed", s).size());
		QElapsedTimer back;
		back.start();
		host.command("more");
		const bool up2 = wait_for([&] { return host.current() == site_app_host::state::reading &&
		                                       !host.view()->discarded(); }, 60000);
		std::printf("  Load More after it: %s in %.1f s\n", up2 ? "page back" : "not back",
		            back.elapsed() / 1000.0);
		spin(15000);
		int after = 0;
		for (const QString &s : feed_app::sources())
			after += int(store.lines("feed", s).size());
		std::printf("  stories %d -> %d\n", before, after);
	}
	host.stop();
	spin(3000);
	print("stopped", measure());
	spin(30000);
	print("+30 s", measure());
	malloc_trim(0);
	spin(1000);
	print("trimmed", measure());
	return 0;
}
