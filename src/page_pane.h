#pragma once

#include <QWidget>

class QLabel;
class QToolButton;

// One of the two sides a page can be on (project.md #side-by-side): what it
// holds, under a strip that names the page and says which side the address
// bar, Back and the rest are about. The strip is there only while both are.
class page_pane : public QWidget {
	Q_OBJECT
public:
	// `closable` has a cross on its strip.
	explicit page_pane(bool closable, QWidget *parent = nullptr);

	// What it shows; the one before is let go of, not deleted.
	void hold(QWidget *page);
	void let_go();
	QWidget *held() const { return m_held; }

	void set_strip(bool shown);
	void set_title(const QString &title);
	void set_active(bool on);

signals:
	void close_asked();

private:
	QWidget     *m_strip = nullptr;
	QLabel      *m_title = nullptr;
	QWidget     *m_held  = nullptr;
};
