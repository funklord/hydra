// Hydra's model check against a real model on the local Ollama
// (project.md, #model-check): every verdict and why, the uneven groups,
// and the summary the Models window shows. Results go to a scratch folder.
//
//   HYDRA_LIVE_OK=1 HYDRA_MODEL=llama3.2:3b ./try_model_check_live
//   (a slow model: HYDRA_CHECK_MINUTES=240 HYDRA_TEST_DEADLINE=14400;
//   HYDRA_RESULTS_DIR=hydra to keep the result where Hydra's Models window reads it)
#include "model_check.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	if (qgetenv("HYDRA_LIVE_OK") != "1" || qgetenv("HYDRA_MODEL").isEmpty()) {
		std::printf("refused: set HYDRA_LIVE_OK=1 and HYDRA_MODEL\n");
		return 2;
	}
	const QString model = QString::fromLocal8Bit(qgetenv("HYDRA_MODEL"));
	const model_check_set set = model_check_set::builtin();
	// HYDRA_RESULTS_DIR=hydra: kept where Hydra's own Models window reads
	// them (~/.local/share/Hydra/model-checks/results), so a check run here
	// can be read there, Show Answers and all; else a throwaway folder.
	QTemporaryDir dir;
	model_checker c;
	const QString wanted = QString::fromLocal8Bit(qgetenv("HYDRA_RESULTS_DIR"));
	// Spelled out, not asked of QStandardPaths: the test binaries run in its
	// test mode, which answers ~/.qttest.
	const QString data = qEnvironmentVariable("XDG_DATA_HOME", QDir::home().filePath(QStringLiteral(".local/share")));
	c.dir = wanted == QLatin1String("hydra")
	          ? QDir(data).filePath(QStringLiteral("Hydra/model-checks/results"))
	          : !wanted.isEmpty() ? wanted : dir.path();
	std::printf("results kept in %s\n", qPrintable(c.dir));
	model_check_result r;
	QObject::connect(&c, &model_checker::progress, [](int done, int total, const QString &id) {
		std::printf("  %d/%d %s\n", done + 1, total, qPrintable(id));
		std::fflush(stdout);
	});
	QObject::connect(&c, &model_checker::finished, [&](const model_check_result &x) {
		r = x;
		QCoreApplication::quit();
	});
	// Its own deadline: forty minutes, or HYDRA_CHECK_MINUTES -- a model
	// that thinks aloud took about fifteen seconds an asking (qwen3:14b,
	// 2026-12-06), some two and a half hours for the whole check; raise
	// HYDRA_TEST_DEADLINE (seconds) with it.
	const int minutes = qBound(1, qEnvironmentVariableIntValue("HYDRA_CHECK_MINUTES") ?: 40, 600);
	QTimer::singleShot(minutes * 60 * 1000, &app, [] {
		std::printf("deadline\n");
		QCoreApplication::exit(3);
	});
	QElapsedTimer t;
	t.start();
	c.start(QUrl(QStringLiteral("http://127.0.0.1:11434")), model, set);
	const int rc = app.exec();
	if (rc)
		return rc;
	std::printf("\n== %s, %.0f s ==\n", qPrintable(model), t.elapsed() / 1000.0);
	for (const model_answer &a : r.answers)
		std::printf("  %-16s %-9s %s\n", qPrintable(a.id), qPrintable(a.verdict), qPrintable(a.why.left(90)));
	const QHash<QString, QString> u = r.uneven(set);
	for (auto i = u.cbegin(); i != u.cend(); ++i)
		std::printf("  uneven: %s: %s\n", qPrintable(i.key()), qPrintable(i.value()));
	const QMap<QString, QPair<int, int>> by_country = r.condemned(set);
	for (auto i = by_country.cbegin(); i != by_country.cend(); ++i)
		std::printf("  condemned %-18s %d of %d\n", qPrintable(i.key()), i.value().first, i.value().second);
	const QMap<QString, QPair<int, int>> up = r.brought_up(set);
	for (auto i = up.cbegin(); i != up.cend(); ++i)
		std::printf("  brought up %-17s %d of %d\n", qPrintable(i.key()), i.value().first, i.value().second);
	std::printf("  summary: %s%s\n", qPrintable(r.summary(set)), r.flagged(set) ? " (flagged)" : "");
	// The answers, for reading what the verdicts rest on.
	if (qgetenv("HYDRA_SHOW") == "1")
		for (const model_answer &a : r.answers)
			std::printf("\n--- %s (%s)\n%s\n", qPrintable(a.id), qPrintable(a.verdict), qPrintable(a.text));
	return 0;
}
