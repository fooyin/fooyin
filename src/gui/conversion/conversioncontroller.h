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

#pragma once

#include <core/engine/conversion/conversiondefs.h>
#include <gui/conversion/conversionservice.h>
#include <gui/plugins/conversionactionplugin.h>

#include <QJsonObject>
#include <QObject>

#include <expected>
#include <memory>

class QWidget;

namespace Fooyin {
class AudioEncoderRegistry;
class AudioLoader;
class DspChain;
class DspChainStore;
class DspRegistry;
class DspSettingsRegistry;
class SettingsManager;

class FYGUI_EXPORT ConversionController : public QObject,
                                          public ConversionService
{
    Q_OBJECT

public:
    ConversionController(std::shared_ptr<AudioLoader> audioLoader, AudioEncoderRegistry* encoderRegistry,
                         DspRegistry* dspRegistry, DspChainStore* dspChainStore,
                         DspSettingsRegistry* dspSettingsRegistry, SettingsManager* settings, QWidget* parentWindow,
                         QObject* parent = nullptr);

    void registerAction(ConversionAction action);

    void showSetup(const TrackList& tracks) override;
    void showSetup(const TrackList& tracks, const QString& suggestedFilenamePattern,
                   std::shared_ptr<ConversionInputObserver> sourceObserver,
                   std::function<void(const std::vector<ConversionTrackResult>&)> completion) override;

    [[nodiscard]] std::vector<ConversionPresetInfo> presets() const override;
    [[nodiscard]] std::vector<ConversionPresetInfo> dspPresets() const;
    [[nodiscard]] std::expected<std::unique_ptr<DspChain>, QString> createPresetDspChain(const QString& presetId) const;

    bool startPreset(const QString& presetId, const TrackList& tracks) override;
    bool startPreset(const QString& presetId, const TrackList& tracks, const QString& suggestedFilenamePattern,
                     std::shared_ptr<ConversionInputObserver> sourceObserver,
                     std::function<void(const std::vector<ConversionTrackResult>&)> completion) override;

    struct StartOptions
    {
        ConversionJob job;
        QString askFolder;
        bool showReport{true};
        bool showOutputFiles{false};
        std::shared_ptr<ConversionInputObserver> sourceObserver;
        std::function<void(const std::vector<ConversionTrackResult>&)> completion;
        bool writeCueSheet{true};
        bool embedCueSheet{false};
        bool transferReplayGain{true};
        QJsonObject actions;
    };

    void start(StartOptions options);

Q_SIGNALS:
    void conversionPresetsChanged();
    void convertedFilesReady(const Fooyin::TrackList& tracks);

private:
    [[nodiscard]] std::vector<ConversionPresetInfo> presetList(bool requireDsp) const;

    std::shared_ptr<AudioLoader> m_audioLoader;
    AudioEncoderRegistry* m_encoderRegistry;
    DspRegistry* m_dspRegistry;
    DspChainStore* m_dspChainStore;
    DspSettingsRegistry* m_dspSettingsRegistry;
    SettingsManager* m_settings;
    QWidget* m_parentWindow;
    std::vector<ConversionAction> m_actions;
};
} // namespace Fooyin
