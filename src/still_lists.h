#pragma once

#include <QAbstractItemView>
#include <QApplication>
#include <QEvent>
#include <QPointer>
#include <QTimer>

// **A click on a row does not scroll the list** (holder, 2026-12-13: "when
// you select things in a list it jumps the view to the start of that row
// ... when you are scrolling around a widget, you rarely want it to jump").
//
// Qt does it on purpose: QAbstractItemView::mousePressEvent keeps the row
// still during the press, then starts `delayedAutoScroll`, and when it
// fires -- a double-click interval and 100 ms later -- it calls scrollTo()
// on the row pressed. A tree view's scrollTo also scrolls sideways to the
// start of the row's column, so in a list wider than the screen, the
// notification history on a phone, every tap threw the view back to the
// left edge half a second later. The press starts that timer only while
// `autoScroll` is on (qabstractitemview.cpp, 6.8 and 6.12 alike).
//
// So, for every item view in the program: autoScroll is off while a press
// is handled, and back on as soon as the event loop turns, which is before
// any drag can begin. What autoScroll is also for stays as it was -- the
// keyboard moving the current row into view, a drag scrolling at the edge.
//
// Header-only and with no Q_OBJECT, so it needs no build file of its own.
class still_lists : public QObject {
public:
	using QObject::QObject;

	static void install() { qApp->installEventFilter(new still_lists(qApp)); }

	// The view whose viewport `o` is, when it scrolls itself after a press.
	static QAbstractItemView *view_of(QObject *o) {
		auto *w = qobject_cast<QWidget *>(o);
		auto *view = w ? qobject_cast<QAbstractItemView *>(w->parentWidget()) : nullptr;
		return view && view->viewport() == w ? view : nullptr;
	}

protected:
	bool eventFilter(QObject *o, QEvent *e) override {
		if (e->type() != QEvent::MouseButtonPress && e->type() != QEvent::MouseButtonDblClick)
			return false;
		QAbstractItemView *view = view_of(o);
		if (!view || !view->hasAutoScroll())
			return false;
		view->setAutoScroll(false);
		QTimer::singleShot(0, view, [v = QPointer<QAbstractItemView>(view)] {
			if (v)
				v->setAutoScroll(true);
		});
		return false;
	}
};
