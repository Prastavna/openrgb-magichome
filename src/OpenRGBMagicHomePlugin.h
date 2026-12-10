/*---------------------------------------------------------*\
| OpenRGBMagicHomePlugin.h                                  |
|                                                           |
|   OpenRGB plugin that exposes a Zengge / Magic Home Wi-Fi |
|   LED controller as an OpenRGB device.                    |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include <QObject>
#include <QCheckBox>
#include <QComboBox>
#include <QWidget>
#include <QtPlugin>

#include <atomic>
#include <string>

#include "AudioAnalyzer.h"
#include "OpenRGBPluginInterface.h"

class MagicHomeDevice;

class OpenRGBMagicHomePlugin : public QObject, public OpenRGBPluginInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OpenRGBPluginInterface_IID FILE "plugin.json")
    Q_INTERFACES(OpenRGBPluginInterface)

public:
    OpenRGBMagicHomePlugin();
    ~OpenRGBMagicHomePlugin() override;

    OpenRGBPluginInfo   GetPluginInfo() override;
    unsigned int        GetPluginAPIVersion() override;

    void                Load(OpenRGBPluginAPIInterface* plugin_api_ptr) override;
    QWidget*            GetWidget() override;
    QMenu*              GetTrayMenu() override;
    void                Unload() override;

    void                OnProfileAboutToLoad() override;
    void                OnProfileLoad(nlohmann::json profile_data) override;
    nlohmann::json      OnProfileSave() override;
    unsigned char*      OnSDKCommand(unsigned int pkt_id, unsigned char* pkt_data, unsigned int* pkt_size) override;

    void                ProfileManagerUpdated(unsigned int update_reason) override;
    void                ResourceManagerUpdated(unsigned int update_reason) override;
    void                SettingsManagerUpdated(unsigned int update_reason) override;

private:
    /*-----------------------------------------------------*\
    | Controller callbacks, invoked by OpenRGB              |
    \*-----------------------------------------------------*/
    static void         UpdateLEDsCallback(void* object_ptr);
    static void         UpdateZoneLEDsCallback(void* object_ptr, int zone);
    static void         UpdateSingleLEDCallback(void* object_ptr, int led);
    static void         UpdateModeCallback(void* object_ptr);
    static void         SaveModeCallback(void* object_ptr);

    void                PushColor();
    unsigned int        GetBrightnessPercent();
    void                LoadConfiguration();
    void                SaveConfiguration();
    void                SaveDefaultConfiguration();
    void                RunSelfTest();
    void                StartAudio();
    void                StopAudio();
    void                HandleAudioFailure();
    QWidget*            BuildControls();
    void                EmbedControls();
    void                HidePluginTab();
    void                ShowPluginTab();
    QTabWidget*         FindDevicesTab();
    int                 FindPluginTabIndex(QTabWidget* devices_tab);
    int                 FindDeviceTabIndex(QTabWidget* devices_tab);

    OpenRGBPluginAPIInterface*  plugin_api      = nullptr;
    RGBControllerInterface*     rgb_controller  = nullptr;
    MagicHomeDevice*            device          = nullptr;

    std::string                 host            = "192.168.0.12";
    unsigned short              port            = 5577;
    std::string                 color_order     = "RGB";

    AudioAnalyzer*              analyzer        = nullptr;
    bool                        audio_enabled   = false;
    std::string                 audio_source    = "system";
    float                       audio_gain      = 1.0f;

    /*-----------------------------------------------------*\
    | Brightness snapshot for the audio thread. Only the     |
    | GUI thread writes it.                                  |
    \*-----------------------------------------------------*/
    std::atomic<unsigned int>   cached_brightness { 100 };

    QCheckBox*                  audio_check     = nullptr;
    QComboBox*                  audio_combo     = nullptr;
    QTimer*                     save_timer      = nullptr;

    QPointer<QWidget>           widget;
    QPointer<QWidget>           controls_box;
    bool                        controls_embedded = false;
    bool                        embedding      = false;
    bool                        unloaded       = false;
    QTimer*                     embed_timer    = nullptr;
    unsigned int                embed_attempts = 0;

    bool                        self_test       = false;
};
