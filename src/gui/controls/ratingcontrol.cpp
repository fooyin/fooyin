/*
 * Fooyin
 * Copyright © 2026, Luke Taylor <luket@pm.me>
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

#include "ratingcontrol.h"

#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/musiclibrary.h>
#include <core/player/playercontroller.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stareditor.h>
#include <utils/starrating.h>

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>

using namespace Qt::StringLiterals;

constexpr double ControlPadding = 0.2;

namespace Fooyin {
namespace {
int paddedControlMargin(int glyphSize)
{
    return static_cast<int>((ControlPadding * glyphSize) / (1.0 - (2.0 * ControlPadding)));
}
} // namespace

class RatingControlEditor : public QWidget
{
    Q_OBJECT

public:
    explicit RatingControlEditor(QWidget* parent = nullptr);

    void setRating(const StarRating& rating);
    void setRatingText(const QString& text);
    void setOrientation(Qt::Orientation orientation);
    void setInteractive(bool enabled);
    void setToolButtonOptions(Settings::Gui::ToolButtonOptions options);

    [[nodiscard]] QSize sizeHint() const override;

Q_SIGNALS:
    void ratingChanged(float rating);

protected:
    void paintEvent(QPaintEvent* /*event*/) override;
    void leaveEvent(QEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    [[nodiscard]] StarRating ratingForSize() const;
    void setCurrentRating(float rating);

    StarRating m_rating;
    QString m_ratingText;
    float m_previewRating{0};
    bool m_stretchEnabled{false};
};

RatingControlEditor::RatingControlEditor(QWidget* parent)
    : QWidget{parent}
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
}

void RatingControlEditor::setRating(const StarRating& rating)
{
    const auto orientation = m_rating.orientation();
    m_rating               = rating;
    m_rating.setOrientation(orientation);
    m_previewRating = rating.rating();

    updateGeometry();
    update();
}

void RatingControlEditor::setRatingText(const QString& text)
{
    m_ratingText = text;
    setToolTip(text.isEmpty() ? QString{} : u"<qt>%1</qt>"_s.arg(text.toHtmlEscaped()));
    update();
}

void RatingControlEditor::setOrientation(Qt::Orientation orientation)
{
    if(m_rating.orientation() != orientation) {
        m_rating.setOrientation(orientation);
        m_previewRating = m_rating.rating();
        updateGeometry();
        update();
    }
}

void RatingControlEditor::setInteractive(bool enabled)
{
    setEnabled(enabled);
    setCursor(enabled ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if(!enabled) {
        m_previewRating = m_rating.rating();
        update();
    }
}

void RatingControlEditor::setToolButtonOptions(Settings::Gui::ToolButtonOptions options)
{
    m_stretchEnabled = options & Settings::Gui::Stretch;

    setSizePolicy(m_stretchEnabled ? QSizePolicy::Preferred : QSizePolicy::Fixed,
                  m_stretchEnabled ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    updateGeometry();
    update();
}

QSize RatingControlEditor::sizeHint() const
{
    const int margin = paddedControlMargin(m_rating.starScale());
    return m_rating.sizeHint() + QSize{2 * margin, 2 * margin};
}

void RatingControlEditor::paintEvent(QPaintEvent*)
{
    QPainter painter{this};

    if(!managedRatingsEnabled()) {
        painter.setPen(palette().color(QPalette::Active, QPalette::WindowText));
        QRect bounds{rect()};
        if(m_rating.orientation() == Qt::Vertical && fontMetrics().horizontalAdvance(m_ratingText) > width()) {
            painter.translate(0, height());
            painter.rotate(-90);
            bounds.setSize(size().transposed());
        }
        painter.drawText(bounds, Qt::AlignCenter,
                         fontMetrics().elidedText(m_ratingText, Qt::ElideRight, bounds.width()));
        return;
    }

    auto displayedRating = ratingForSize();
    displayedRating.setRating(m_previewRating);
    displayedRating.paint(&painter, rect(), palette(), StarRating::EditMode::Editable, Qt::AlignCenter);
}

void RatingControlEditor::leaveEvent(QEvent* event)
{
    m_previewRating = m_rating.rating();
    update();
    QWidget::leaveEvent(event);
}

void RatingControlEditor::mouseMoveEvent(QMouseEvent* event)
{
    if(isEnabled()) {
        m_previewRating
            = StarEditor::ratingAtPosition(event->position().toPoint(), rect(), ratingForSize(), Qt::AlignCenter);
        update();
    }

    QWidget::mouseMoveEvent(event);
}

void RatingControlEditor::mouseReleaseEvent(QMouseEvent* event)
{
    if(isEnabled() && event->button() == Qt::LeftButton) {
        setCurrentRating(
            StarEditor::ratingAtPosition(event->position().toPoint(), rect(), ratingForSize(), Qt::AlignCenter));
        event->accept();
        return;
    }

    QWidget::mouseReleaseEvent(event);
}

void RatingControlEditor::keyPressEvent(QKeyEvent* event)
{
    if(isEnabled() && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Down)) {
        setCurrentRating(m_rating.steppedRating(-1));
        event->accept();
        return;
    }
    if(isEnabled() && (event->key() == Qt::Key_Right || event->key() == Qt::Key_Up)) {
        setCurrentRating(m_rating.steppedRating(1));
        event->accept();
        return;
    }
    if(isEnabled() && (event->key() == Qt::Key_Delete || event->key() == Qt::Key_0)) {
        setCurrentRating(0.0F);
        event->accept();
        return;
    }

    QWidget::keyPressEvent(event);
}

StarRating RatingControlEditor::ratingForSize() const
{
    auto rating{m_rating};

    if(m_stretchEnabled) {
        const int padding   = static_cast<int>(ControlPadding * std::min(width(), height()));
        const bool vertical = m_rating.orientation() == Qt::Vertical;
        const int length    = vertical ? height() : width();
        const int thickness = vertical ? width() : height();
        const int scale     = std::min(thickness - (2 * padding), (length - (2 * padding)) / rating.maxStarCount());
        rating.setStarScale(std::max(m_rating.starScale(), scale));
    }

    return rating;
}

void RatingControlEditor::setCurrentRating(float rating)
{
    m_rating.setRating(rating);
    m_previewRating = rating;
    update();
    Q_EMIT ratingChanged(rating);
}

RatingControl::RatingControl(PlayerController* playerController, MusicLibrary* library, SettingsManager* settings,
                             QWidget* parent)
    : FyWidget{parent}
    , m_playerController{playerController}
    , m_library{library}
    , m_settings{settings}
    , m_editor{new RatingControlEditor(this)}
    , m_orientation{Qt::Horizontal}
    , m_autoOrientation{true}
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_editor);

    QObject::connect(m_editor, &RatingControlEditor::ratingChanged, this, &RatingControl::changeRating);
    QObject::connect(m_library, &MusicLibrary::tracksSorted, this, &RatingControl::updateAppearance);
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this, &RatingControl::updateTrack);
    QObject::connect(m_playerController, &PlayerController::currentTrackUpdated, this, &RatingControl::updateTrack);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this,
                     [this] { updateTrack(m_playerController->currentTrack()); });

    const auto updateToolButtonOptions = [this](int value) {
        const auto options = static_cast<Settings::Gui::ToolButtonOptions>(value);
        const bool stretch = options & Settings::Gui::Stretch;
        setSizePolicy(stretch ? QSizePolicy::Preferred : QSizePolicy::Fixed,
                      stretch ? QSizePolicy::Preferred : QSizePolicy::Fixed);
        m_editor->setToolButtonOptions(options);
    };
    updateToolButtonOptions(m_settings->value<Settings::Gui::ToolButtonStyle>());
    m_settings->subscribe<Settings::Gui::ToolButtonStyle>(this, updateToolButtonOptions);

    m_settings->subscribe<Settings::Gui::TrackEditorAppearance>(this, &RatingControl::updateAppearance);

    updateTrack(m_playerController->currentTrack());
}

QString RatingControl::name() const
{
    return tr("Rating Control");
}

QString RatingControl::layoutName() const
{
    return u"RatingControl"_s;
}

void RatingControl::saveLayoutData(QJsonObject& layout)
{
    if(!m_autoOrientation) {
        layout["Orientation"_L1] = m_orientation;
    }
}

void RatingControl::loadLayoutData(const QJsonObject& layout)
{
    if(layout.contains("Orientation"_L1)) {
        const auto orientation = static_cast<Qt::Orientation>(layout.value("Orientation"_L1).toInt());
        if(orientation == Qt::Horizontal || orientation == Qt::Vertical) {
            m_orientation     = orientation;
            m_autoOrientation = false;
            updateOrientation();
        }
    }
}

void RatingControl::populateContextMenu(QMenu* menu)
{
    Gui::addOrientationMenu(menu, this,
                            {.title      = tr("Orientation"),
                             .automatic  = tr("Automatic"),
                             .horizontal = tr("Horizontal"),
                             .vertical   = tr("Vertical")},
                            m_autoOrientation, m_orientation, [this](std::optional<Qt::Orientation> orientation) {
                                m_autoOrientation = !orientation.has_value();
                                if(orientation) {
                                    m_orientation = *orientation;
                                }
                                updateOrientation();
                            });
}

void RatingControl::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateContextMenu(menu);
    menu->popup(event->globalPos());
}

void RatingControl::resizeEvent(QResizeEvent* event)
{
    updateOrientation();
    FyWidget::resizeEvent(event);
}

void RatingControl::updateOrientation()
{
    auto orientation{m_orientation};
    if(m_autoOrientation) {
        orientation = automaticOrientation();
    }
    m_editor->setOrientation(orientation);
    updateOrientationConstraints(m_autoOrientation, layout()->minimumSize().expandedTo(m_editor->sizeHint()));
    if(!m_autoOrientation || findToolbar()) {
        setMinimumSize(m_editor->sizeHint());
    }
}

void RatingControl::updateTrack(const Track& track)
{
    const bool managed    = managedRatingsEnabled();
    const float rating    = managed && track.isValid() ? std::max(0.0F, track.rating()) : 0.0F;
    const auto appearance = m_settings->value<Settings::Gui::TrackEditorAppearance>().value<TrackEditorAppearance>();
    StarRating starRating{rating,
                          5,
                          appearance.starRatingSize,
                          appearance.ratingStarColours,
                          appearance.unratedStarColour,
                          appearance.ratingSymbols};
    if(managed) {
        starRating.setRatingSteps(m_library->ratingSteps(track));
    }
    else {
        m_editor->setRatingText(track.isValid() ? track.rawRatingTag(u"RATING"_s) : QString{});
    }
    starRating.setSymbolFont(appearance.ratingSymbolFont);
    m_editor->setRating(starRating);
    m_editor->setInteractive(managed && starRating.ratingSteps() > 0 && track.isValid()
                             && m_playerController->playState() != Player::PlayState::Stopped);
    updateOrientation();
}

void RatingControl::updateAppearance()
{
    updateTrack(m_playerController->currentTrack());
}

void RatingControl::changeRating(float rating)
{
    Track track = m_playerController->currentTrack();
    if(!track.isValid() || m_playerController->playState() == Player::PlayState::Stopped) {
        return;
    }

    track.setRating(rating);
    updateTrack(track);
    Q_EMIT trackRated(track);
}
} // namespace Fooyin

#include "moc_ratingcontrol.cpp"
#include "ratingcontrol.moc"
