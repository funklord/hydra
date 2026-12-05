#pragma once

#include "model_check.h"

#include <QDialog>
#include <QUrl>

class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class ollama_provider;

// **Choosing the local model** (project.md, #model-check): the models Hydra
// offers and the ones already here, each saying who made it and whether its
// training data is published; any other by its name (an abliterated one
// from Hugging Face, "hf.co/<user>/<repo>"); downloaded when asked, with
// its size said first; and checked, the answers behind every verdict
// readable.
class model_picker_dialog : public QDialog {
	Q_OBJECT
public:
	model_picker_dialog(const QUrl &endpoint, const QString &current, QWidget *parent = nullptr);

	QString chosen() const { return m_chosen; }
	// The checks a person can run: Hydra's own, then their own files.
	static QList<model_check_set> check_sets(const QString &own_dir = own_checks_dir());
	static QString own_checks_dir();
	// The parties this person has said are safe for them to ignore.
	static QStringList ignored();

	// For a suite.
	model_pull *puller() const { return m_pull; }
	model_checker *checker() const { return m_check; }
	QTreeWidget *table() const { return m_table; }

private:
	void fill();
	void select_tag(const QString &tag);
	QString selected_tag() const;
	void update_buttons();
	void show_answers(const QString &tag);
	void installed_now(const QStringList &tags);

	QUrl m_endpoint;
	QString m_chosen;
	QStringList m_installed;
	QStringList m_extra;   // named by the person here
	QList<model_check_set> m_sets;
	QTreeWidget *m_table = nullptr;
	QLineEdit *m_other = nullptr;
	QComboBox *m_set = nullptr;
	QLabel *m_counted = nullptr;   // which parties count
	void update_counted();
	void choose_ignored();
	QPushButton *m_get = nullptr, *m_run = nullptr, *m_answers = nullptr, *m_use = nullptr, *m_stop = nullptr;
	QProgressBar *m_bar = nullptr;
	QLabel *m_state = nullptr;
	model_pull *m_pull = nullptr;
	model_checker *m_check = nullptr;
	ollama_provider *m_probe = nullptr;
};
