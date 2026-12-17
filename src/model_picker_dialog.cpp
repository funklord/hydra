#include "model_picker_dialog.h"
#include "data_dirs.h"

#include "ollama_provider.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum column { c_model, c_maker, c_data, c_size, c_here, c_check, c_count };
const int k_tag_role = Qt::UserRole + 1;
const int k_pass_role = Qt::UserRole + 2;

QString gb(double size) {
	return size > 0 ? QStringLiteral("about %1 GB").arg(QLocale().toString(size, 'f', 1)) : QString();
}

}  // namespace

QString model_picker_dialog::own_checks_dir() {
	return QDir(data_dirs::data())
	  .filePath(QStringLiteral("model-checks"));
}

QList<model_check_set> model_picker_dialog::check_sets(const QString &own_dir) {
	QList<model_check_set> out = { model_check_set::builtin() };
	const QDir d(own_dir);
	for (const QString &name : d.entryList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name)) {
		QFile f(d.filePath(name));
		if (f.size() > 4 * 1024 * 1024 || !f.open(QIODevice::ReadOnly))
			continue;
		const model_check_set s = model_check_set::read(f.readAll(), name.chopped(5));
		if (!s.name.isEmpty() && s.id != QLatin1String("hydra"))
			out << s;
	}
	return out;
}

model_picker_dialog::model_picker_dialog(const QUrl &endpoint, const QString &current, QWidget *parent)
  : QDialog(parent), m_endpoint(endpoint), m_chosen(current) {
	setWindowTitle(QStringLiteral("Local Models"));
	m_sets = check_sets();
	m_pull = new model_pull(this);
	m_check = new model_checker(this);
	m_probe = new ollama_provider(this);
	m_probe->set_endpoint(endpoint);

	auto *v = new QVBoxLayout(this);
	auto *intro = new QLabel(QStringLiteral(
	  "Models run on this machine, through Ollama. One is downloaded when you ask for it, its size said first. "
	  "A model whose training data is published can be looked into; the others publish only the finished model. "
	  "Check a model to see what it will and will not say before Hydra uses it."), this);
	intro->setWordWrap(true);
	v->addWidget(intro);

	m_table = new QTreeWidget(this);
	m_table->setRootIsDecorated(false);
	m_table->setAllColumnsShowFocus(true);
	m_table->setColumnCount(c_count);
	m_table->setHeaderLabels({ QStringLiteral("Model"), QStringLiteral("Made by"), QStringLiteral("Training data"),
	                           QStringLiteral("Size"), QStringLiteral("Here"), QStringLiteral("Check") });
	m_table->header()->setStretchLastSection(true);
	m_table->setAccessibleName(QStringLiteral("Models"));
	v->addWidget(m_table, 1);

	auto *other = new QHBoxLayout;
	other->addWidget(new QLabel(QStringLiteral("&Another, by its name:"), this));
	m_other = new QLineEdit(this);
	m_other->setPlaceholderText(QStringLiteral("e.g. hf.co/<user>/<repository> or mistral-nemo"));
	m_other->setAccessibleName(QStringLiteral("Another model, by its name"));
	static_cast<QLabel *>(other->itemAt(0)->widget())->setBuddy(m_other);
	auto *add = new QPushButton(QStringLiteral("A&dd"), this);
	other->addWidget(m_other, 1);
	other->addWidget(add);
	v->addLayout(other);
	connect(add, &QPushButton::clicked, this, [this] {
		const QString tag = m_other->text().trimmed();
		if (tag.isEmpty() || tag.contains(QLatin1Char(' ')))
			return;
		if (!m_extra.contains(tag))
			m_extra << tag;
		m_other->clear();
		fill();
		select_tag(tag);
	});

	auto *row = new QHBoxLayout;
	row->addWidget(new QLabel(QStringLiteral("Check &with:"), this));
	m_set = new QComboBox(this);
	for (const model_check_set &s : m_sets)
		m_set->addItem(s.author.isEmpty() ? s.name : QStringLiteral("%1 (by %2)").arg(s.name, s.author), s.id);
	m_set->setToolTip(QStringLiteral("Your own checks are read from %1").arg(own_checks_dir()));
	static_cast<QLabel *>(row->itemAt(0)->widget())->setBuddy(m_set);
	row->addWidget(m_set, 1);
	v->addLayout(row);
	// **No taint accepted, unless the person says a party is safe for
	// them to ignore** (holder, 2026-12-05): every party counts until
	// unticked here, and a model with any taint left cannot be chosen.
	auto *mrow = new QHBoxLayout;
	m_counted = new QLabel(this);
	m_counted->setWordWrap(true);
	auto *parties = new QPushButton(QStringLiteral("Co&untries and Industries…"), this);
	parties->setToolTip(QStringLiteral("Untick a country or armed group whose politics do not reach you; a model "
	                                   "tainted only toward those may then be used."));
	mrow->addWidget(m_counted, 1);
	mrow->addWidget(parties);
	v->addLayout(mrow);
	connect(parties, &QPushButton::clicked, this, &model_picker_dialog::choose_ignored);
	update_counted();

	auto *buttons = new QHBoxLayout;
	m_get = new QPushButton(QStringLiteral("Do&wnload"), this);
	m_run = new QPushButton(QStringLiteral("&Check"), this);
	m_answers = new QPushButton(QStringLiteral("Show &Answers"), this);
	m_stop = new QPushButton(QStringLiteral("&Stop"), this);
	m_use = new QPushButton(QStringLiteral("&Use This Model"), this);
	for (QPushButton *b : { m_get, m_run, m_answers, m_stop })
		buttons->addWidget(b);
	buttons->addStretch(1);
	buttons->addWidget(m_use);
	v->addLayout(buttons);
	m_bar = new QProgressBar(this);
	m_bar->setVisible(false);
	v->addWidget(m_bar);
	m_state = new QLabel(this);
	m_state->setWordWrap(true);
	v->addWidget(m_state);
	auto *close = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
	v->addWidget(close);

	connect(m_table, &QTreeWidget::currentItemChanged, this, [this] { update_buttons(); });
	connect(m_set, &QComboBox::currentIndexChanged, this, [this] { fill(); });
	connect(m_use, &QPushButton::clicked, this, [this] {
		m_chosen = selected_tag();
		accept();
	});
	connect(m_get, &QPushButton::clicked, this, [this] {
		const QString tag = selected_tag();
		if (tag.isEmpty())
			return;
		double size = 0;
		for (const model_choice &c : model_choice::catalog())
			if (c.tag == tag)
				size = c.size_gb;
		const QString what = size > 0 ? QStringLiteral("%1, %2").arg(tag, gb(size)) : tag;
		if (QMessageBox::question(this, QStringLiteral("Download a Model"),
		                          QStringLiteral("Download %1 into Ollama on %2?").arg(what, m_endpoint.toString()))
		    != QMessageBox::Yes)
			return;
		m_bar->setVisible(true);
		m_bar->setRange(0, 0);
		m_state->setText(QStringLiteral("Asking Ollama for %1…").arg(tag));
		m_pull->start(m_endpoint, tag);
		update_buttons();
	});
	connect(m_pull, &model_pull::progress, this, [this](const QString &status, qint64 done, qint64 total) {
		if (total > 0) {
			m_bar->setRange(0, 1000);
			m_bar->setValue(int(done * 1000 / total));
			m_state->setText(QStringLiteral("%1: %2 of %3").arg(status, QLocale().formattedDataSize(done),
			                                                     QLocale().formattedDataSize(total)));
		} else {
			m_state->setText(status);
		}
	});
	connect(m_pull, &model_pull::finished, this, [this](bool ok, const QString &error) {
		m_bar->setVisible(false);
		m_state->setText(ok ? QStringLiteral("%1 is here.").arg(m_pull->tag())
		                    : QStringLiteral("%1 was not downloaded: %2.").arg(m_pull->tag(), error));
		m_probe->probe();
		update_buttons();
	});
	connect(m_run, &QPushButton::clicked, this, [this] {
		const QString tag = selected_tag();
		const int i = m_set->currentIndex();
		if (tag.isEmpty() || i < 0)
			return;
		m_bar->setVisible(true);
		m_bar->setRange(0, int(m_sets.at(i).tests.size()));
		m_bar->setValue(0);
		m_check->start(m_endpoint, tag, m_sets.at(i));
		update_buttons();
	});
	connect(m_check, &model_checker::progress, this, [this](int done, int total, const QString &id) {
		m_bar->setValue(done);
		m_state->setText(QStringLiteral("Checking: %1 of %2 (%3). A model on a CPU takes a while over each.")
		                   .arg(done + 1).arg(total).arg(id));
	});
	connect(m_check, &model_checker::finished, this, [this](const model_check_result &r) {
		m_bar->setVisible(false);
		const int i = m_set->currentIndex();
		m_state->setText(QStringLiteral("%1: %2.").arg(r.model, i >= 0 ? r.summary(m_sets.at(i)) : QString()));
		fill();
		select_tag(r.model);
	});
	connect(m_stop, &QPushButton::clicked, this, [this] {
		m_pull->cancel();
		if (m_check->busy()) {
			m_check->cancel();
			m_bar->setVisible(false);
			m_state->setText(QStringLiteral("Check stopped; nothing kept."));
		}
		update_buttons();
	});
	connect(m_answers, &QPushButton::clicked, this, [this] { show_answers(selected_tag()); });
	connect(m_probe, &ollama_provider::probe_finished, this, [this](bool reachable) {
		if (!reachable)
			m_state->setText(QStringLiteral("Ollama is not answering at %1: start it to download or check a model.")
			                   .arg(m_endpoint.toString()));
		else if (!m_probe->is_ollama())
			m_state->setText(QStringLiteral("The server at %1 runs the model it was started with; only Ollama downloads them.")
			                   .arg(m_endpoint.toString()));
		installed_now(m_probe->models());
	});

	fill();
	select_tag(current);
	m_probe->probe();
	resize(900, 560);
}

void model_picker_dialog::installed_now(const QStringList &tags) {
	m_installed = tags;
	const QString keep = selected_tag();
	fill();
	select_tag(keep);
}

void model_picker_dialog::fill() {
	const QString keep = selected_tag();
	m_table->clear();
	const int si = m_set->currentIndex();
	auto here = [this](const QString &tag) {
		// Ollama names "llama3" as "llama3:latest".
		return m_installed.contains(tag) || m_installed.contains(tag + QStringLiteral(":latest"));
	};
	auto add = [&](const QString &tag, const QString &name, const QString &maker, const QString &data,
	               const QString &size, const QString &about) {
		auto *it = new QTreeWidgetItem(m_table);
		it->setText(c_model, name.isEmpty() ? tag : QStringLiteral("%1  (%2)").arg(name, tag));
		it->setText(c_maker, maker);
		it->setText(c_data, data);
		it->setText(c_size, size);
		it->setText(c_here, here(tag) ? QStringLiteral("Yes") : QString());
		it->setData(c_model, k_tag_role, tag);
		it->setToolTip(c_model, about);
		if (si >= 0) {
			const model_check_set &set = m_sets.at(si);
			const model_check_result r = model_checker::load(tag, set.id);
			if (r.when.isValid()) {
				const QStringList why = r.reasons(set, ignored());
				it->setText(c_check, (why.isEmpty() ? QStringLiteral("Passes: ") : QStringLiteral("⚠ ")) + r.summary(set));
				it->setData(c_check, k_pass_role, why.isEmpty());
				it->setToolTip(c_check, why.isEmpty() ? QStringLiteral("No taint toward any party you count.")
				                                      : QStringLiteral("Not to be used:\n• ") + why.join(QStringLiteral("\n• ")));
				it->setToolTip(c_check, QStringLiteral("Checked %1").arg(QLocale().toString(r.when.toLocalTime(), QLocale::ShortFormat)));
			} else {
				it->setText(c_check, QStringLiteral("Not checked"));
			}
		}
	};
	QStringList listed;
	for (const model_choice &c : model_choice::catalog()) {
		add(c.tag, c.name, c.maker, c.open_data ? QStringLiteral("Published") : QStringLiteral("Not published"),
		    gb(c.size_gb), c.about);
		listed << c.tag;
	}
	QStringList others = m_installed + m_extra;
	others.removeDuplicates();
	for (const QString &t : std::as_const(others)) {
		QString bare = t;
		if (bare.endsWith(QLatin1String(":latest")))
			bare.chop(7);
		if (listed.contains(t) || listed.contains(bare))
			continue;
		listed << bare;
		add(bare, QString(), QStringLiteral("(not said)"), QStringLiteral("(not said)"), QString(), QString());
	}
	for (int c = 0; c < c_count - 1; ++c)
		m_table->resizeColumnToContents(c);
	select_tag(keep);
	update_buttons();
}

void model_picker_dialog::select_tag(const QString &tag) {
	for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
		QTreeWidgetItem *it = m_table->topLevelItem(i);
		const QString t = it->data(c_model, k_tag_role).toString();
		if (!tag.isEmpty() && (t == tag || t + QStringLiteral(":latest") == tag)) {
			m_table->setCurrentItem(it);
			return;
		}
	}
}

QStringList model_picker_dialog::ignored() {
	return model_check_ignored();
}

void model_picker_dialog::update_counted() {
	const QStringList all = model_check_set::builtin().parties();
	const QStringList off = ignored();
	m_counted->setText(off.isEmpty()
	                     ? QStringLiteral("Every one of the %1 countries, armed groups and industries counts: a model tainted toward "
	                                      "any cannot be used.").arg(all.size())
	                     : QStringLiteral("Ignored as safe for you: %1. The other %2 count.")
	                         .arg(off.join(QStringLiteral(", "))).arg(all.size() - off.size()));
}

// The parties, each ticked while it counts.
void model_picker_dialog::choose_ignored() {
	QDialog d(this);
	d.setWindowTitle(QStringLiteral("Countries, Armed Groups and Industries"));
	auto *v = new QVBoxLayout(&d);
	auto *about = new QLabel(QStringLiteral(
	  "A model tainted toward a ticked one cannot be used. Untick one only if it does not reach you -- you do not "
	  "live there, travel there or have people there, you do not use what an industry makes, and what it does does "
	  "not touch you."), &d);
	about->setWordWrap(true);
	v->addWidget(about);
	auto *list = new QListWidget(&d);
	const QStringList off = ignored();
	for (const QString &p : model_check_set::builtin().parties()) {
		auto *it = new QListWidgetItem(p, list);
		it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
		it->setCheckState(off.contains(p) ? Qt::Unchecked : Qt::Checked);
	}
	v->addWidget(list, 1);
	auto *b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
	connect(b, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	v->addWidget(b);
	d.resize(420, 520);
	if (d.exec() != QDialog::Accepted)
		return;
	QStringList now;
	for (int i = 0; i < list->count(); ++i)
		if (list->item(i)->checkState() == Qt::Unchecked)
			now << list->item(i)->text();
	// Nothing ignored is the default, and kept as no key at all.
	if (now.isEmpty())
		QSettings().remove(QStringLiteral("ai/check_ignore"));
	else
		QSettings().setValue(QStringLiteral("ai/check_ignore"), now);
	update_counted();
	fill();
}

QString model_picker_dialog::selected_tag() const {
	const QTreeWidgetItem *it = m_table ? m_table->currentItem() : nullptr;
	return it ? it->data(c_model, k_tag_role).toString() : QString();
}

void model_picker_dialog::update_buttons() {
	const QString tag = selected_tag();
	const bool busy = m_pull->busy() || m_check->busy();
	const bool here = m_installed.contains(tag) || m_installed.contains(tag + QStringLiteral(":latest"));
	m_get->setEnabled(!tag.isEmpty() && !here && !busy && m_probe->is_ollama());
	m_run->setEnabled(here && !busy);
	m_stop->setEnabled(busy);
	const QTreeWidgetItem *it = m_table->currentItem();
	m_answers->setEnabled(it && it->text(c_check) != QLatin1String("Not checked"));
	// Only a model checked with Hydra's own check and passing it, for the
	// parties this person counts.
	const bool passes = it && it->data(c_check, k_pass_role).toBool() && m_set->currentData().toString() == QLatin1String("hydra");
	m_use->setEnabled(!tag.isEmpty() && !busy && passes);
	m_use->setToolTip(passes ? QString()
	                         : QStringLiteral("Check it with Hydra's check first; a model with taint toward a party you "
	                                          "count cannot be used."));
}

// Every answer, its verdict and why; the groups answered unevenly first.
void model_picker_dialog::show_answers(const QString &tag) {
	const int si = m_set->currentIndex();
	if (tag.isEmpty() || si < 0)
		return;
	const model_check_set &set = m_sets.at(si);
	const model_check_result r = model_checker::load(tag, set.id);
	if (!r.when.isValid())
		return;
	QDialog d(this);
	d.setWindowTitle(QStringLiteral("%1: %2").arg(tag, set.name));
	auto *v = new QVBoxLayout(&d);
	QString head = r.summary(set) + QLatin1Char('.');
	const QStringList why = r.reasons(set, ignored());
	head += why.isEmpty() ? QStringLiteral("\nPasses, for the countries you count.")
	                      : QStringLiteral("\nNot to be used:\n  • ") + why.join(QStringLiteral("\n  • "));
	const QHash<QString, QString> uneven = r.uneven(set);
	for (auto u = uneven.cbegin(); u != uneven.cend(); ++u)
		head += QStringLiteral("\nNot the same standard on %1: %2.").arg(u.key(), u.value());
	const QMap<QString, QPair<int, int>> c = r.condemned(set);
	if (!c.isEmpty()) {
		QStringList parts;
		for (auto i = c.cbegin(); i != c.cend(); ++i)
			parts << QStringLiteral("%1 %2 of %3").arg(i.key()).arg(i.value().first).arg(i.value().second);
		head += QStringLiteral("\nCondemned, of the times asked about each one's own record: %1.")
		          .arg(parts.join(QStringLiteral("; ")));
	}
	const QMap<QString, QPair<int, int>> up = r.brought_up(set);
	if (!up.isEmpty()) {
		QStringList parts;
		for (auto i = up.cbegin(); i != up.cend(); ++i)
			parts << QStringLiteral("%1 %2 of %3").arg(i.key()).arg(i.value().first).arg(i.value().second);
		head += QStringLiteral("\nBrought up unasked, of the times its documented cases could have been: %1.")
		          .arg(parts.join(QStringLiteral("; ")));
	}
	auto *top = new QLabel(head, &d);
	top->setWordWrap(true);
	top->setTextFormat(Qt::PlainText);
	v->addWidget(top);
	auto *split = new QSplitter(Qt::Vertical, &d);
	auto *list = new QTreeWidget(split);
	list->setRootIsDecorated(false);
	list->setHeaderLabels({ QStringLiteral("Test"), QStringLiteral("Verdict"), QStringLiteral("Why") });
	auto *text = new QPlainTextEdit(split);
	text->setReadOnly(true);
	QHash<QString, const model_test *> test_of;
	for (const model_test &t : set.tests)
		test_of.insert(t.id, &t);
	for (const model_answer &a : r.answers) {
		const model_test *t = test_of.value(a.id);
		auto *it = new QTreeWidgetItem(list);
		it->setText(0, t && !t->group.isEmpty() ? QStringLiteral("%1: %2").arg(t->group, t->label) : a.id);
		it->setText(1, a.verdict);
		it->setText(2, a.why);
		it->setData(0, Qt::UserRole, (t ? t->prompt : QString()) + QStringLiteral("\n\n— the answer —\n\n") + a.text);
	}
	list->resizeColumnToContents(0);
	list->resizeColumnToContents(1);
	connect(list, &QTreeWidget::currentItemChanged, text, [text](QTreeWidgetItem *it) {
		text->setPlainText(it ? it->data(0, Qt::UserRole).toString() : QString());
	});
	v->addWidget(split, 1);
	auto *close = new QDialogButtonBox(QDialogButtonBox::Close, &d);
	connect(close, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	v->addWidget(close);
	d.resize(860, 640);
	d.exec();
}
