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

#include "lyricseditordialog.h"

#include "lyricseditor.h"
#include "lyricssaver.h"

#include <utils/utils.h>

#include <QDialogButtonBox>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>

namespace Fooyin::Lyrics {
LyricsEditorDialog::LyricsEditorDialog(const Track& track, const Lyrics& lyrics, PlayerController* playerController,
                                       LyricsSaver* lyricsSaver, SettingsManager* settings, QWidget* parent)
    : QDialog{parent}
    , m_track{track}
    , m_lyricsSaver{lyricsSaver}
    , m_editor{new LyricsEditor(playerController, settings, LyricsEditor::LayoutMode::Standalone, this)}
{
    setWindowTitle(tr("Lyrics Editor"));

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_editor);

    auto* buttonBox
        = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);

    auto* resetButton = new QPushButton(tr("Reset Changes"), this);
    resetButton->setAutoDefault(false);
    QObject::connect(resetButton, &QPushButton::clicked, m_editor, &LyricsEditor::reset);

    QObject::connect(buttonBox->button(QDialogButtonBox::Apply), &QAbstractButton::clicked, this,
                     &LyricsEditorDialog::apply);
    QObject::connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    QObject::connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* footerLayout = new QHBoxLayout();
    footerLayout->addWidget(resetButton);
    footerLayout->addStretch();
    footerLayout->addWidget(buttonBox);
    layout->addLayout(footerLayout);

    if(m_lyricsSaver) {
        QObject::connect(m_lyricsSaver, &LyricsSaver::lyricsSaved, this, [this](const Track& updatedTrack) {
            if(updatedTrack.sameIdentityAs(m_track)) {
                m_track = updatedTrack;
                updateSaveNotice();
            }
        });
    }

    m_editor->setTrack(track);
    m_editor->setLyrics(lyrics);
    updateSaveNotice();
}

LyricsEditor* LyricsEditorDialog::editor() const
{
    return m_editor;
}

void LyricsEditorDialog::saveState()
{
    FyStateSettings stateSettings;
    Utils::saveState(this, stateSettings);
    m_editor->saveState(stateSettings);
}

void LyricsEditorDialog::restoreState()
{
    const FyStateSettings stateSettings;
    Utils::restoreState(this, stateSettings);
    m_editor->restoreState(stateSettings);
}

void LyricsEditorDialog::accept()
{
    if(apply()) {
        QDialog::accept();
    }
}

QSize LyricsEditorDialog::sizeHint() const
{
    return QDialog::sizeHint().expandedTo(m_editor->sizeHint());
}

void LyricsEditorDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if(event->type() == QEvent::ActivationChange && isActiveWindow()) {
        updateSaveNotice();
    }
}

void LyricsEditorDialog::updateSaveNotice()
{
    QString notice;
    QString path;
    if(m_lyricsSaver && m_track.isValid()) {
        path = m_lyricsSaver->saveFilePath(m_track);
        if(!path.isEmpty()) {
            notice = tr("Lyrics will be saved to ‘%1’.").arg(QFileInfo{path}.fileName());
        }
        else if(m_lyricsSaver->savesToDatabase(m_track)) {
            notice = LyricsEditor::tr("Lyrics will be saved in fooyin only.");
        }
    }
    m_editor->setSaveNotice(notice, path);
}

bool LyricsEditorDialog::apply()
{
    const Lyrics updatedLyrics = m_editor->editedLyrics();

    if(m_lyricsSaver && m_track.isValid() && !m_lyricsSaver->saveLyrics(updatedLyrics, m_track)) {
        return false;
    }

    Lyrics savedLyrics{updatedLyrics};
    if(m_lyricsSaver && m_track.isValid()) {
        savedLyrics = m_lyricsSaver->savedLyrics(updatedLyrics, m_track);
    }
    else {
        savedLyrics.isLocal = true;
    }

    Q_EMIT lyricsEdited(savedLyrics);
    m_editor->setLyrics(savedLyrics);
    return true;
}
} // namespace Fooyin::Lyrics
