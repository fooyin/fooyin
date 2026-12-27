/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include <gui/widgets/extendabletableview.h>

#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/widgets/elidedlabel.h>
#include <utils/actions/widgetcontext.h>
#include <utils/crypto.h>
#include <utils/modelutils.h>
#include <utils/utils.h>

#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyle>
#include <QTextDocument>
#include <QToolButton>

#include <algorithm>

constexpr auto ButtonAreaHeight = 45;

namespace Fooyin {
namespace {
class ExtendableToolArea : public QWidget
{
    Q_OBJECT

public:
    explicit ExtendableToolArea(QWidget* parent = nullptr)
        : QWidget{parent}
        , m_toolLayout{new QHBoxLayout()}
        , m_customToolLayout{new QHBoxLayout()}
        , m_trailingToolLayout{new QHBoxLayout()}
    {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(10, 5, 10, 5);

        layout->addLayout(m_toolLayout);
        layout->addLayout(m_customToolLayout);
        layout->addStretch();
        layout->addLayout(m_trailingToolLayout);
    }

    void addTool(QWidget* widget) const
    {
        m_toolLayout->addWidget(widget);
    }

    void addCustomTool(QWidget* widget, Qt::Alignment alignment) const
    {
        if(alignment.testFlag(Qt::AlignRight)) {
            m_trailingToolLayout->addWidget(widget);
        }
        else {
            m_customToolLayout->addWidget(widget);
        }
    }

    void setError(const QString& message)
    {
        if(message.isEmpty()) {
            if(m_error) {
                m_warning->hide();
                m_error->hide();
            }
            return;
        }

        if(!m_error) {
            m_warning = new QLabel(this);

            const int size = style()->pixelMetric(QStyle::PM_SmallIconSize);
            auto icon      = Gui::iconFromTheme(Constants::Icons::Warning, palette());
            if(icon.isNull()) {
                icon = style()->standardIcon(QStyle::SP_MessageBoxWarning);
            }
            m_warning->setPixmap(icon.pixmap({size, size}, devicePixelRatioF()));

            m_error = new ElidedLabel(this);
            m_error->setTextFormat(Qt::PlainText);
            m_error->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

            m_trailingToolLayout->addWidget(m_warning);
            m_trailingToolLayout->addWidget(m_error);
        }

        m_error->setText(message.simplified());

        const QString tooltip = Qt::convertFromPlainText(message, Qt::WhiteSpaceNormal);
        m_warning->setToolTip(tooltip);
        m_error->setToolTip(tooltip);

        m_warning->show();
        m_error->show();
    }

    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return {0, std::max(ButtonAreaHeight, QWidget::sizeHint().height())};
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        return {0, std::max(ButtonAreaHeight, QWidget::sizeHint().height())};
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPainter painter{this};
        painter.fillRect(event->rect(), palette().alternateBase());
    }

private:
    QHBoxLayout* m_toolLayout;
    QHBoxLayout* m_customToolLayout;
    QHBoxLayout* m_trailingToolLayout;
    QLabel* m_warning{nullptr};
    ElidedLabel* m_error{nullptr};
};
} // namespace

void ExtendableTableModel::moveRowsUp(const QModelIndexList& /*indexes*/) { }

void ExtendableTableModel::moveRowsDown(const QModelIndexList& /*indexes*/) { }

void ExtendableTableModel::invalidateData()
{
    beginResetModel();
    endResetModel();
}

class ExtendableTableViewPrivate
{
public:
    ExtendableTableViewPrivate(ExtendableTableView* self, const ExtendableTableView::Tools& tools);

    void updateToolArea() const;
    void updateTools();

    void handleNewRow();
    void handleRemoveRow() const;
    void handleMoveUp() const;
    void handleMoveDown() const;

    ExtendableTableView* m_self;

    QPointer<ExtendableTableModel> m_model;
    std::function<ExtendableTableModel::ValidationError()> m_validator;
    int m_column{0};
    bool m_editOnAdd{true};
    ExtendableTableView::Tools m_tools;
    Context m_context;
    ExtendableToolArea* m_toolArea;

    QAction* m_add;
    QAction* m_remove;
    QPointer<QAction> m_moveUp;
    QPointer<QAction> m_moveDown;

    QToolButton* m_addButton;
    QToolButton* m_removeButton;
    QPointer<QToolButton> m_moveUpButton;
    QPointer<QToolButton> m_moveDownButton;
};

ExtendableTableViewPrivate::ExtendableTableViewPrivate(ExtendableTableView* self,
                                                       const ExtendableTableView::Tools& tools)
    : m_self{self}
    , m_tools{tools}
    , m_context{Id{"Context.ExtendableTableView."}.append(Utils::generateUniqueHash())}
    , m_toolArea{new ExtendableToolArea(m_self)}
    , m_add{new QAction(ExtendableTableView::tr("Add"), m_self)}
    , m_remove{new QAction(ExtendableTableView::tr("Remove"), m_self)}
    , m_addButton{new QToolButton(m_self)}
    , m_removeButton{new QToolButton(m_self)}
{
    Gui::setThemeIcon(m_add, Constants::Icons::Add);
    Gui::setThemeIcon(m_remove, Constants::Icons::Remove);

    m_add->setShortcut(QKeySequence::New);
    m_add->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_remove->setShortcut(QKeySequence::Delete);
    m_remove->setShortcutContext(Qt::WidgetWithChildrenShortcut);

    QObject::connect(m_add, &QAction::triggered, m_self, [this] { handleNewRow(); });
    QObject::connect(m_remove, &QAction::triggered, m_self, [this] { handleRemoveRow(); });

    m_self->addAction(m_add);
    m_self->addAction(m_remove);

    m_addButton->setDefaultAction(m_add);
    m_toolArea->addTool(m_addButton);
    m_removeButton->setDefaultAction(m_remove);
    m_toolArea->addTool(m_removeButton);

    updateTools();
}

void ExtendableTableViewPrivate::updateToolArea() const
{
    const QRect rect         = m_self->contentsRect();
    const int toolAreaHeight = m_toolArea->sizeHint().height();
    const int scrollbarHeight
        = m_self->horizontalScrollBar()->isVisible() ? m_self->horizontalScrollBar()->height() : 0;
    m_toolArea->setGeometry(rect.x(), rect.bottom() + 1 - toolAreaHeight - scrollbarHeight, rect.width(),
                            toolAreaHeight);

    auto margins = m_self->viewportMargins();
    margins.setBottom(toolAreaHeight);
    m_self->setViewportMargins(margins);
}

void ExtendableTableViewPrivate::updateTools()
{
    if(m_tools & ExtendableTableView::Move) {
        if(!m_moveUp) {
            m_moveUp = new QAction(ExtendableTableView::tr("Move Up"), m_self);
            Gui::setThemeIcon(m_moveUp, Constants::Icons::Up);
            QObject::connect(m_moveUp, &QAction::triggered, m_self, [this] { handleMoveUp(); });

            m_moveUpButton = new QToolButton(m_self);
            m_moveUpButton->setDefaultAction(m_moveUp);
            m_toolArea->addTool(m_moveUpButton);
        }
        if(!m_moveDown) {
            m_moveDown = new QAction(ExtendableTableView::tr("Move Down"), m_self);
            Gui::setThemeIcon(m_moveDown, Constants::Icons::Down);
            QObject::connect(m_moveDown, &QAction::triggered, m_self, [this] { handleMoveDown(); });

            m_moveDownButton = new QToolButton(m_self);
            m_moveDownButton->setDefaultAction(m_moveDown);
            m_toolArea->addTool(m_moveDownButton);
        }
    }
    else {
        if(m_moveUp) {
            m_moveUp->deleteLater();
        }
        if(m_moveUpButton) {
            m_moveUpButton->deleteLater();
        }
        if(m_moveDown) {
            m_moveDown->deleteLater();
        }
        if(m_moveDownButton) {
            m_moveDownButton->deleteLater();
        }
    }
}

void ExtendableTableViewPrivate::handleNewRow()
{
    if(!m_model) {
        return;
    }

    if(m_add->menu()) {
        m_addButton->showMenu();
        return;
    }

    QObject::connect(
        m_model, &QAbstractItemModel::rowsInserted, m_self,
        [this](const QModelIndex& parent, int first) {
            const QModelIndex index = m_model->index(first, m_column, parent);
            if(index.isValid()) {
                m_self->scrollTo(index, QAbstractItemView::EnsureVisible);
                m_self->setCurrentIndex(index);
                if(m_editOnAdd) {
                    m_self->edit(index);
                }
            }
        },
        Qt::SingleShotConnection);

    m_model->addPendingRow();
}

void ExtendableTableViewPrivate::handleRemoveRow() const
{
    if(!m_model) {
        return;
    }

    const QModelIndexList selected = m_self->selectionModel()->selectedIndexes();

    // Removing a draft immediately shifts the rows below it
    std::set<int, std::greater<>> rows;
    std::ranges::transform(selected, std::inserter(rows, rows.begin()),
                           [](const QModelIndex& index) { return index.row(); });
    std::ranges::for_each(rows, [this](const int row) { m_model->removeRow(row); });
}

void ExtendableTableViewPrivate::handleMoveUp() const
{
    if(!m_model) {
        return;
    }

    std::set<QModelIndex> uniqueRows;
    const QModelIndexList selected = m_self->selectionModel()->selectedIndexes();
    for(const auto& index : selected) {
        uniqueRows.emplace(index.siblingAtColumn(0));
    }
    QModelIndexList rows;
    for(const auto& index : uniqueRows) {
        rows.emplace_back(index);
    }
    std::ranges::sort(rows);

    const auto ranges = Utils::getIndexRanges(rows);

    for(const auto& range : ranges) {
        m_model->moveRowsUp(range);
    }
}

void ExtendableTableViewPrivate::handleMoveDown() const
{
    if(!m_model) {
        return;
    }

    std::set<QModelIndex> uniqueRows;
    const QModelIndexList selected = m_self->selectionModel()->selectedIndexes();
    for(const auto& index : selected) {
        uniqueRows.emplace(index.siblingAtColumn(0));
    }
    QModelIndexList rows;
    for(const auto& index : uniqueRows) {
        rows.emplace_back(index);
    }
    std::ranges::sort(rows);

    const auto ranges = Utils::getIndexRanges(rows);

    for(const auto& range : ranges) {
        m_model->moveRowsDown(range);
    }
}

ExtendableTableView::ExtendableTableView(QWidget* parent)
    : ExtendableTableView{{None}, parent}
{ }

ExtendableTableView::ExtendableTableView(const Tools& tools, QWidget* parent)
    : QTableView{parent}
    , p{std::make_unique<ExtendableTableViewPrivate>(this, tools)}
{ }

ExtendableTableView::~ExtendableTableView() = default;

void ExtendableTableView::setTools(const Tools& tools)
{
    p->m_tools = tools;
    p->updateTools();
}

void ExtendableTableView::setToolButtonStyle(Qt::ToolButtonStyle style)
{
    p->m_addButton->setToolButtonStyle(style);
    p->m_removeButton->setToolButtonStyle(style);

    if(p->m_moveUpButton) {
        p->m_moveUpButton->setToolButtonStyle(style);
    }
    if(p->m_moveDownButton) {
        p->m_moveDownButton->setToolButtonStyle(style);
    }
}

void ExtendableTableView::addCustomTool(QWidget* widget)
{
    addCustomTool(widget, {});
}

void ExtendableTableView::addCustomTool(QWidget* widget, Qt::Alignment alignment)
{
    if(widget) {
        p->m_toolArea->addCustomTool(widget, alignment);
    }
}

void ExtendableTableView::setExtendableModel(ExtendableTableModel* model)
{
    if(!model || p->m_model == model) {
        return;
    }

    if(p->m_model) {
        QObject::disconnect(p->m_model, nullptr, p->m_toolArea, nullptr);
    }
    p->m_model     = model;
    p->m_validator = {};
    p->m_toolArea->setError({});
    setModel(model);

    const auto refresh = [this] {
        refreshValidation();
    };
    QObject::connect(model, &QAbstractItemModel::dataChanged, p->m_toolArea, refresh);
    QObject::connect(model, &QAbstractItemModel::rowsInserted, p->m_toolArea, refresh);
    QObject::connect(model, &QAbstractItemModel::rowsRemoved, p->m_toolArea, refresh);
    QObject::connect(model, &QAbstractItemModel::rowsMoved, p->m_toolArea, refresh);
    QObject::connect(model, &QAbstractItemModel::modelReset, p->m_toolArea, refresh);

    QObject::connect(
        model, &ExtendableTableModel::pendingRowCancelled, p->m_toolArea,
        [this, model] {
            // We can't remove the row in setData, so we use a queued signal to remove it once setData returns
            if(p->m_model == model) {
                model->removePendingRow();
            }
        },
        Qt::QueuedConnection);
}

void ExtendableTableView::setExtendableColumn(int column)
{
    p->m_column = column;
}

void ExtendableTableView::setEditOnAdd(bool enabled)
{
    p->m_editOnAdd = enabled;
}

ExtendableTableModel::ValidationError
ExtendableTableView::validate(std::function<ExtendableTableModel::ValidationError()> validator)
{
    p->m_validator = std::move(validator);

    const auto error = refreshValidation();
    if(error.index.isValid() && !isColumnHidden(error.index.column())) {
        setCurrentIndex(error.index);
        scrollTo(error.index, EnsureVisible);
        setFocus();
    }
    return error;
}

ExtendableTableModel::ValidationError ExtendableTableView::refreshValidation()
{
    if(!p->m_validator || !p->m_model) {
        return {};
    }

    const auto error = p->m_validator();
    p->m_toolArea->setError(error.message);
    if(!error.index.isValid()) {
        p->m_validator = {};
    }
    return error;
}

QToolButton* ExtendableTableView::addRowButton() const
{
    return p->m_addButton;
}

QToolButton* ExtendableTableView::removeRowButton() const
{
    return p->m_removeButton;
}

QAction* ExtendableTableView::addRowAction() const
{
    return p->m_add;
}

QAction* ExtendableTableView::removeRowAction() const
{
    return p->m_remove;
}

QAction* ExtendableTableView::moveUpAction() const
{
    return p->m_moveUp;
}

QAction* ExtendableTableView::moveDownAction() const
{
    return p->m_moveDown;
}

Context ExtendableTableView::context() const
{
    return p->m_context;
}

QSize ExtendableTableView::sizeHint() const
{
    QSize hint = QTableView::sizeHint();
    hint.rheight() += p->m_toolArea->sizeHint().height();
    return hint;
}

QSize ExtendableTableView::minimumSizeHint() const
{
    QSize hint = QTableView::minimumSizeHint();
    if(p->m_addButton->toolButtonStyle() == Qt::ToolButtonTextBesideIcon) {
        hint.setWidth(std::max(hint.width(), p->m_toolArea->layout()->minimumSize().width() + (2 * frameWidth())));
    }
    hint.rheight() += p->m_toolArea->sizeHint().height();
    return hint;
}

void ExtendableTableView::scrollTo(const QModelIndex& index, ScrollHint hint)
{
    if(!index.isValid() || index.row() < model()->rowCount() - 1) {
        QTableView::scrollTo(index, hint);
        return;
    }

    const QRect lastItemRect = visualRect(index);
    QTableView::scrollTo(index, hint);
    const QRect visibleRect = viewport()->rect();

    // Fixes issues with scrolling to last index with a bottom margin
    if(!visibleRect.contains(lastItemRect.bottomRight())) {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}

void ExtendableTableView::setupContextActions(QMenu* /*menu*/, const QPoint& /*pos*/) { }

void ExtendableTableView::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    setupContextActions(menu, event->pos());
    menu->addSeparator();

    menu->addAction(p->m_add);
    if(indexAt(event->pos()).isValid()) {
        menu->addAction(p->m_remove);
    }

    menu->popup(event->globalPos());
}

void ExtendableTableView::resizeEvent(QResizeEvent* event)
{
    QTableView::resizeEvent(event);

    p->updateToolArea();
}

void ExtendableTableView::mousePressEvent(QMouseEvent* event)
{
    if(event->button() > Qt::RightButton) {
        event->ignore();
        return;
    }
    QTableView::mousePressEvent(event);
}
} // namespace Fooyin

#include "extendabletableview.moc"
#include "gui/widgets/moc_extendabletableview.cpp"
