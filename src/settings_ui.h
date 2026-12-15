#pragma once

class QLabel;
class QLineEdit;
class QString;
class QWidget;

// The pieces every settings page is built from, shared with the pages a
// component brings of its own (kiosk.cpp). Defined in settings_dialog.cpp.
namespace settings_ui {

// A description: dimmed and one step smaller, "context, not a setting".
QLabel *dim_label(const QString &text, QWidget *parent);
// A section heading: bold, with a hairline under it.
QWidget *section_heading(const QString &text, QWidget *parent);
// A row: the title and its description on the left, the control on the
// right. `wide` for controls that hold text rather than a choice.
QWidget *settings_row(const QString &title, const QString &help,
                       QWidget *control, QWidget *parent, bool wide = false);
// Sets a line edit's text showing its start, not its tail.
void put_value(QLineEdit *box, const QString &value);

}  // namespace settings_ui
