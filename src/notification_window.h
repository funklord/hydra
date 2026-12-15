#pragma once

#include <QDialog>

class empty_state;
class QTreeWidgetItem;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTabBar;
class QTreeWidget;
class notification_store;

// **The viewer and the rules editor for the notification filter**
// (project.md, #notification-filter; holder, 2026-12-10). Qt Widgets, so the
// same window serves the desktop now and the Android app later.
//
//   History  the whole history searched as a mail search is, newest first,
//            each with what the filter does with it now and why; and under
//            it the four marks for the one selected -- highlight, strengthen,
//            weaken, ban, and unmark -- with how far a mark reaches. What
//            decided each is an icon in its first column; noise -- marked
//            so, or ongoing -- is listed apart, under its own tab, so what
//            is left is what is worth sorting (#notification-noise).
//   Rules    the person's rules file, its problems said as it is typed, and
//            the marks listed as the rules they are; and what a loud one
//            does on the phone, ticked, which is the file's `alert` line.
//
// It works on a store it is given and saves through it; nothing here reads
// or writes a file itself.
class notification_window : public QDialog {
	Q_OBJECT
public:
	explicit notification_window(notification_store *store, QWidget *parent = nullptr);

	// Rebuild the list from the store: after a keep, a mark, a save.
	void refresh();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	// The reason's column: as wide as 22 characters where there is room,
	// never more than a quarter of the list, so on a phone the notification
	// itself keeps the width.
	void fit_why();
	void mark(const QString &what);
	void check_rules();
	void save_rules();
	// The `alert` line of the rules being edited, from the three boxes.
	void write_alert();
	void show_error(const QString &text);
	// On a phone: says when the phone's own notification sound is still on,
	// which the tiers expect off (#notification-tiers).
	void check_sound();
	QWidget        *m_sound_note = nullptr;

	notification_store *m_store = nullptr;
	QLineEdit      *m_search = nullptr;
	// **Groups and order** (holder, 2026-12-15): which group the list shows,
	// and whether it is newest first or loudest first.
	QComboBox      *m_group = nullptr;
	QComboBox      *m_order = nullptr;
	void group_this();
	QLabel         *m_search_problems = nullptr;
	QTabBar        *m_which = nullptr;     // to sort, or noise
	QTreeWidget    *m_list = nullptr;
	empty_state    *m_empty = nullptr;
	QLabel         *m_count = nullptr;
	QComboBox      *m_reach = nullptr;
	QLineEdit      *m_words = nullptr;
	QList<QPushButton *> m_mark_buttons;
	QPushButton    *m_noise = nullptr;     // Noise, or Not Noise on the noise tab
	QPushButton    *m_varies = nullptr;    // Varies, or Not Varies on one it reaches
	void show_varies(QTreeWidgetItem *row);
	QPlainTextEdit *m_rules = nullptr;
	QListWidget    *m_rule_problems = nullptr;
	QListWidget    *m_marks = nullptr;
	QPushButton    *m_save = nullptr;
	// Each effect a loud one may have, with its `notification_alert` flag.
	QList<QPair<QCheckBox *, int>> m_effects;
	int effects_ticked() const;
	bool            m_showing_alert = false;   // the boxes set from the text, not by a click
	QLabel         *m_error = nullptr;
};
