/* panel.h — one panel: up button + address text + folder view + status strip.
 *
 * Composition follows upstream 7zFM's per-panel chrome (band 1: the single Up One Level
 * button, band 2: the address display, then the list), as far as a Qt layout goes;
 * toolbar and address share a horizontal header strip. Two rules here:
 *   1. The path box is upstream's ComboBoxEx: it shows the folder's address, a path
 *      typed into it opens with Enter as upstream binds a panel to it (Escape puts the
 *      address back, Tab returns to the list), and its list, worked out by the core each
 *      time it drops down (zpf_route_address_list), holds the folders along the path and
 *      the roots; a pick opens one. The list is emptied once it closes, so no key, wheel
 *      or lost focus opens an entry of a list not shown.
 *   2. The up button mirrors folder prop 101 through the model (enabled iff the
 *      engine answers a parent); at the virtual Volumes top it is disabled.
 * The button triggers ZpfFolderView::navigateUp() — the same entry Backspace uses —
 * so refusal naming lives in exactly one place.
 */
#ifndef ZPF_PANEL_H
#define ZPF_PANEL_H

#include <QWidget>

class QComboBox;
class QLabel;
class QToolButton;
class QToolBar;
class ZpfFolderModel;
class ZpfFolderView;

class ZpfPanel : public QWidget {
  Q_OBJECT

public:
  explicit ZpfPanel(QWidget *parent = nullptr);

  /* Install the model on the view, wire chrome to it, and paint current state. */
  void setFolderModel(ZpfFolderModel *model);

  /* First-open of a folder on the bound model (openFolder semantics: fresh state). */
  bool openFolder(const QString &absPath, QString *error);

  ZpfFolderView *view() const { return view_; }
  QToolBar *toolbar() const { return toolbar_; }
  QWidget *statusStrip() const { return status_; }
  QToolButton *upButton() const { return up_; }
  QComboBox *addressCombo() const { return address_; }
  /* Each entry's indent in the path box's list (its item data). */
  static constexpr int kAddressIndentRole = Qt::UserRole + 1;
  /* The address as the model derives it from folder props — display truth, not combo echo. */
  QString addressText() const;
  QString selectionStatusText() const;
  /* The path box takes the focus, its text selected, and with drop its list drops down
   * (upstream's SetFocusToPath: Alt+F1, Alt+F2). */
  void focusAddress(bool drop);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  /* A drop on the panel outside its list (path box, status bar, toolbar): on the panel's
   * folder, as upstream's panel takes it (ZpfFileClipboard::panelDrop). */
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragMoveEvent(QDragMoveEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private slots:
  void refreshChrome();
  void refreshStatus();

private:
  void fillAddressList();
  void emptyAddressList();
  /* A path typed or picked, opened as upstream's BindToPathAndRefresh: the list takes
   * the focus once it opens; the box shows the folder shown either way. */
  void openAddress(const QByteArray &path);
  QString shownAddress_;
  QToolBar *toolbar_;
  QWidget *status_;
  QToolButton *up_;
  QComboBox *address_;
  ZpfFolderView *view_;
  ZpfFolderModel *model_;
  QLabel *selection_status_;
  // The free-space line, read off the window's thread; the path it was
  // asked for last, whose line shows.
  class ZpfSpaceReader *space_reader_ = nullptr;
  QString space_path_;
};

#endif /* ZPF_PANEL_H */
