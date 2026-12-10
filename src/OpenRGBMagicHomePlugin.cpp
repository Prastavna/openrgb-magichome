/*---------------------------------------------------------*\
| OpenRGBMagicHomePlugin.cpp                                |
|                                                           |
|   OpenRGB plugin that exposes a Zengge / Magic Home Wi-Fi |
|   LED controller as an OpenRGB device.                    |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "OpenRGBMagicHomePlugin.h"
#include "MagicHomeDevice.h"

#include <QApplication>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QSlider>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <system_error>

/*---------------------------------------------------------*\
| LogManager level values, duplicated here so the plugin    |
| does not need to include LogManager.h                     |
\*---------------------------------------------------------*/
static const unsigned int LOG_LEVEL_ERROR   = 1;
static const unsigned int LOG_LEVEL_WARNING = 2;
static const unsigned int LOG_LEVEL_INFO    = 3;

#define PLUGIN_NAME         "Magic Home"
#define PLUGIN_VERSION      "1.0.0"
#define PLUGIN_DESCRIPTION  "Zengge / Magic Home Wi-Fi RGB controller (TCP 5577)"
#define CONFIG_FILENAME     "magichome.json"

static const float AUDIO_GAIN_MIN = 0.1f;
static const float AUDIO_GAIN_MAX = 5.0f;

/*---------------------------------------------------------*\
| Config values reach the log as %s. Strip control bytes so  |
| a crafted value cannot forge extra log lines.              |
\*---------------------------------------------------------*/
static std::string SanitizeForLog(const std::string& value)
{
    std::string clean = value;

    for(char& character : clean)
    {
        unsigned char byte = (unsigned char)character;

        if(byte < 0x20 || byte == 0x7F)
        {
            character = '?';
        }
    }

    return(clean);
}

OpenRGBMagicHomePlugin::OpenRGBMagicHomePlugin()
{

}

OpenRGBMagicHomePlugin::~OpenRGBMagicHomePlugin()
{
    Unload();
}

OpenRGBPluginInfo OpenRGBMagicHomePlugin::GetPluginInfo()
{
    OpenRGBPluginInfo info;

    info.Name               = PLUGIN_NAME;
    info.Description        = PLUGIN_DESCRIPTION;
    info.Version            = PLUGIN_VERSION;
    info.Commit             = "";
    info.URL                = "";
    info.Location           = OPENRGB_PLUGIN_LOCATION_DEVICES;
    info.Label              = PLUGIN_NAME;
    info.TabIconString      = "";
    info.ProtocolVersion    = 0;

    return(info);
}

unsigned int OpenRGBMagicHomePlugin::GetPluginAPIVersion()
{
    return(OPENRGB_PLUGIN_API_VERSION);
}

void OpenRGBMagicHomePlugin::LoadConfiguration()
{
    if(plugin_api == nullptr)
    {
        return;
    }

    filesystem::path config_path = plugin_api->GetConfigurationDirectory() / CONFIG_FILENAME;

    if(!filesystem::exists(config_path))
    {
        SaveDefaultConfiguration();
        return;
    }

    try
    {
        /*-------------------------------------------------*\
        | An empty file is the result of an interrupted     |
        | write. Treat it as missing and rebuild it.        |
        \*-------------------------------------------------*/
        std::error_code size_error;
        std::uintmax_t size = filesystem::file_size(config_path, size_error);

        if(!size_error && size == 0)
        {
            SaveDefaultConfiguration();
            return;
        }

        std::ifstream stream(config_path.string());

        if(!stream.is_open())
        {
            return;
        }

        nlohmann::json config;
        stream >> config;

        /*-------------------------------------------------*\
        | Read into locals and commit only after every field |
        | is validated, so a bad field cannot leave a half  |
        | applied configuration.                            |
        \*-------------------------------------------------*/
        std::string     new_host        = host;
        unsigned short  new_port        = port;
        bool            new_self_test   = self_test;
        std::string     new_color_order = color_order;

        bool            new_audio_enabled   = audio_enabled;
        std::string     new_audio_source    = audio_source;
        float           new_audio_gain      = audio_gain;

        if(config.contains("host") && config["host"].is_string())
        {
            new_host = config["host"].get<std::string>();
        }

        if(config.contains("port") && config["port"].is_number_unsigned())
        {
            std::uint64_t value = config["port"].get<std::uint64_t>();

            if(value >= 1 && value <= 65535)
            {
                new_port = (unsigned short)value;
            }
            else
            {
                plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                                     "Magic Home: port %llu out of range, using %u",
                                     (unsigned long long)value, (unsigned int)new_port);
            }
        }

        if(config.contains("selftest") && config["selftest"].is_boolean())
        {
            new_self_test = config["selftest"].get<bool>();
        }

        if(config.contains("color_order") && config["color_order"].is_string())
        {
            new_color_order = config["color_order"].get<std::string>();
        }

        if(config.contains("audio") && config["audio"].is_object())
        {
            nlohmann::json audio = config["audio"];

            if(audio.contains("enabled") && audio["enabled"].is_boolean())
            {
                new_audio_enabled = audio["enabled"].get<bool>();
            }

            if(audio.contains("source") && audio["source"].is_string())
            {
                std::string source = audio["source"].get<std::string>();

                if(source == "mic" || source == "system")
                {
                    new_audio_source = source;
                }
                else
                {
                    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                                         "Magic Home: unknown audio source %s, using system",
                                         SanitizeForLog(source).c_str());
                }
            }

            if(audio.contains("gain") && audio["gain"].is_number())
            {
                double gain = audio["gain"].get<double>();

                if(std::isfinite(gain))
                {
                    new_audio_gain = (float)std::clamp(gain, (double)AUDIO_GAIN_MIN, (double)AUDIO_GAIN_MAX);
                }
            }
        }

        host            = new_host;
        port            = new_port;
        self_test       = new_self_test;
        color_order     = new_color_order;

        audio_enabled   = new_audio_enabled;
        audio_source    = new_audio_source;
        audio_gain      = new_audio_gain;
    }
    catch(const nlohmann::json::parse_error& error)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_ERROR,
                             "Magic Home: cannot read configuration: %s",
                             SanitizeForLog(error.what()).c_str());

        /*-------------------------------------------------*\
        | Keep the unreadable file for the user, then build  |
        | a working configuration from the defaults.         |
        \*-------------------------------------------------*/
        std::error_code rename_error;
        filesystem::path bad_path = config_path;
        bad_path += ".bad";

        filesystem::rename(config_path, bad_path, rename_error);

        if(!rename_error)
        {
            SaveDefaultConfiguration();
        }
    }
    catch(const std::exception& error)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_ERROR,
                             "Magic Home: cannot read configuration: %s",
                             SanitizeForLog(error.what()).c_str());
    }
}

void OpenRGBMagicHomePlugin::SaveConfiguration()
{
    if(plugin_api == nullptr)
    {
        return;
    }

    filesystem::path config_path = plugin_api->GetConfigurationDirectory() / CONFIG_FILENAME;
    filesystem::path temp_path   = plugin_api->GetConfigurationDirectory() / (std::string(CONFIG_FILENAME) + ".tmp");

    try
    {
        nlohmann::json config;

        config["host"]          = host;
        config["port"]          = port;
        config["color_order"]   = color_order;
        config["selftest"]      = self_test;

        config["audio"]         = nlohmann::json::object();
        config["audio"]["enabled"]  = audio_enabled;
        config["audio"]["source"]   = audio_source;
        config["audio"]["gain"]     = audio_gain;

        /*-------------------------------------------------*\
        | Write a temporary file, verify it, then rename it |
        | over the configuration. A failed or interrupted   |
        | write cannot truncate the previous file.          |
        \*-------------------------------------------------*/
        {
            std::ofstream stream(temp_path.string(), std::ios::out | std::ios::trunc);

            if(!stream.is_open())
            {
                plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                                     "Magic Home: cannot open configuration for writing");

                return;
            }

            stream << config.dump(4) << std::endl;
            stream.flush();

            if(!stream.good())
            {
                stream.close();

                std::error_code remove_error;
                filesystem::remove(temp_path, remove_error);

                plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                                     "Magic Home: cannot write configuration");

                return;
            }
        }

        std::error_code rename_error;
        filesystem::rename(temp_path, config_path, rename_error);

        if(rename_error)
        {
            std::error_code remove_error;
            filesystem::remove(temp_path, remove_error);

            plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                                 "Magic Home: cannot replace configuration: %s",
                                 rename_error.message().c_str());
        }
    }
    catch(const std::exception& error)
    {
        std::error_code remove_error;
        filesystem::remove(temp_path, remove_error);

        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                             "Magic Home: cannot write configuration: %s",
                             SanitizeForLog(error.what()).c_str());
    }
}

void OpenRGBMagicHomePlugin::SaveDefaultConfiguration()
{
    SaveConfiguration();
}

void OpenRGBMagicHomePlugin::Load(OpenRGBPluginAPIInterface* plugin_api_ptr)
{
    if(plugin_api_ptr == nullptr)
    {
        return;
    }

    plugin_api = plugin_api_ptr;

    unloaded = false;

    LoadConfiguration();

    device = new MagicHomeDevice(host, port, color_order);

    /*-----------------------------------------------------*\
    | Describe the device to OpenRGB                        |
    \*-----------------------------------------------------*/
    RGBController_Setup setup;

    setup.name          = "Magic Home RGB";
    setup.vendor        = "Zengge";
    setup.description   = "Magic Home Wi-Fi RGB controller";
    setup.location      = device->GetLocation();
    setup.serial        = "";
    setup.version       = PLUGIN_VERSION;
    setup.configuration = "";
    setup.type          = DEVICE_TYPE_LIGHT;
    setup.flags         = CONTROLLER_FLAG_VIRTUAL;
    setup.active_mode   = 0;
    setup.object_ptr    = this;

    /*-----------------------------------------------------*\
    | One physical colour channel, so one zone with one LED |
    \*-----------------------------------------------------*/
    led channel;

    channel.name        = "Colour";
    channel.value       = 0;

    setup.leds.push_back(channel);

    zone bulb;

    bulb.name           = "Bulb";
    bulb.type           = ZONE_TYPE_SINGLE;
    bulb.leds_count     = 1;
    bulb.leds_min       = 1;
    bulb.leds_max       = 1;
    bulb.start_idx      = 0;

    setup.zones.push_back(bulb);

    mode direct_mode;

    direct_mode.name        = "Direct";
    direct_mode.value       = 0;
    direct_mode.flags       = MODE_FLAG_HAS_PER_LED_COLOR | MODE_FLAG_HAS_BRIGHTNESS;
    direct_mode.color_mode  = MODE_COLORS_PER_LED;
    direct_mode.colors_min  = 1;
    direct_mode.colors_max  = 1;
    direct_mode.brightness_min = 0;
    direct_mode.brightness_max = 100;
    direct_mode.brightness     = 100;
    direct_mode.colors.resize(1);

    setup.modes.push_back(direct_mode);

    /*-----------------------------------------------------*\
    | Wire the update hooks                                 |
    \*-----------------------------------------------------*/
    setup.DeviceConfigureZone                          = nullptr;
    setup.DeviceUpdateLEDs                             = &OpenRGBMagicHomePlugin::UpdateLEDsCallback;
    setup.DeviceUpdateZoneLEDs                         = &OpenRGBMagicHomePlugin::UpdateZoneLEDsCallback;
    setup.DeviceUpdateSingleLED                        = &OpenRGBMagicHomePlugin::UpdateSingleLEDCallback;
    setup.DeviceUpdateMode                             = &OpenRGBMagicHomePlugin::UpdateModeCallback;
    setup.DeviceUpdateZoneMode                         = nullptr;
    setup.DeviceSaveMode                               = &OpenRGBMagicHomePlugin::SaveModeCallback;
    setup.DeviceUpdateDeviceSpecificConfiguration      = nullptr;
    setup.DeviceUpdateDeviceSpecificZoneConfiguration  = nullptr;

    rgb_controller = plugin_api->CreateVirtualRGBController(&setup);

    if(rgb_controller == nullptr)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_ERROR,
                             "Magic Home: cannot create virtual controller");

        /*-------------------------------------------------*\
        | The device starts a worker thread. Release it on  |
        | a failed load so no thread outlives the failure.  |
        \*-------------------------------------------------*/
        delete device;
        device = nullptr;

        return;
    }

    plugin_api->RegisterVirtualRGBControllerInThread(rgb_controller);

    if(!device->IsColorOrderValid())
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                             "Magic Home: invalid color_order, using RGB");

        color_order = "RGB";
    }

    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO,
                         "Magic Home: registered virtual device at %s, color order %s",
                         SanitizeForLog(device->GetLocation()).c_str(),
                         SanitizeForLog(color_order).c_str());

    save_timer = new QTimer(this);
    save_timer->setSingleShot(true);
    save_timer->setInterval(400);

    connect(save_timer, &QTimer::timeout, this, [this]() { SaveConfiguration(); });

    widget = BuildControls();

    if(audio_enabled)
    {
        StartAudio();
    }

    /*-----------------------------------------------------*\
    | Optional diagnostic, enabled by "selftest": true in   |
    | the configuration file. Drives the registered device  |
    | through the same path the user interface uses.        |
    \*-----------------------------------------------------*/
    if(self_test)
    {
        QTimer::singleShot(3000, this, [this]() { RunSelfTest(); });
    }

    /*-----------------------------------------------------*\
    | The device page exists only after OpenRGB has built   |
    | the tab for the controller, which happens in the      |
    | background registration thread. Hide the placeholder  |
    | tab at once so two entries never show at the same     |
    | time, then poll until the device page can take it.    |
    \*-----------------------------------------------------*/
    QTimer::singleShot(0, this, [this]() { HidePluginTab(); });
    QTimer::singleShot(40, this, [this]() { HidePluginTab(); });

    embed_timer = new QTimer(this);
    embed_timer->setInterval(120);

    connect(embed_timer, &QTimer::timeout, this, [this]()
    {
        EmbedControls();

        embed_attempts++;

        if(controls_embedded)
        {
            embed_timer->stop();
        }
        else if(embed_attempts > 50)
        {
            /*---------------------------------------------*\
            | Give up hiding the tab when the device page   |
            | never appears, so the controls stay reachable |
            \*---------------------------------------------*/
            ShowPluginTab();
            embed_timer->stop();
        }
    });

    embed_timer->start();
}

QWidget* OpenRGBMagicHomePlugin::BuildControls()
{
    QWidget* panel = new QWidget();
    QGridLayout* layout = new QGridLayout(panel);

    layout->setContentsMargins(0, 0, 0, 0);

    /*-----------------------------------------------------*\
    | Compact two column layout                             |
    \*-----------------------------------------------------*/
    layout->setColumnStretch(1, 1);
    layout->setVerticalSpacing(4);

    QCheckBox* check = new QCheckBox(QString("React to audio"), panel);

    check->setChecked(audio_enabled);
    check->setToolTip(QString("Pitch sets hue, volume sets brightness."));

    QComboBox* combo = new QComboBox(panel);

    combo->addItem("System audio", "system");
    combo->addItem("Microphone", "mic");
    combo->setCurrentIndex(audio_source == "mic" ? 1 : 0);
    combo->setEnabled(audio_enabled);

    /*-----------------------------------------------------*\
    | Sensitivity                                          |
    \*-----------------------------------------------------*/
    QLabel* gain_label = new QLabel(QString("Sensitivity: %1x").arg(QString::number(audio_gain, 'f', 1)), panel);

    QSlider* gain_slider = new QSlider(Qt::Horizontal, panel);

    gain_slider->setRange(10, 500);
    gain_slider->setValue((int)(audio_gain * 100.0f + 0.5f));
    gain_slider->setToolTip(QString("Scales the measured volume before it becomes brightness"));

    layout->addWidget(check, 0, 0);
    layout->addWidget(combo, 0, 1);
    layout->addWidget(gain_label, 1, 0);
    layout->addWidget(gain_slider, 1, 1);

    QString location = (device != nullptr) ? QString::fromStdString(device->GetLocation()) : QString();

    QLabel* info = new QLabel(QString("%1  %2")
                              .arg(location)
                              .arg(QString::fromStdString(color_order)), panel);

    info->setTextFormat(Qt::PlainText);
    info->setEnabled(false);

    layout->addWidget(info, 2, 0, 1, 2);

    audio_check = check;
    audio_combo = combo;

    connect(gain_slider, &QSlider::valueChanged, this, [this, gain_label](int value)
    {
        audio_gain = (float)value / 100.0f;

        gain_label->setText(QString("Sensitivity: %1x").arg(QString::number(audio_gain, 'f', 1)));

        if(analyzer != nullptr)
        {
            analyzer->SetGain(audio_gain);
        }

        if(save_timer != nullptr)
        {
            save_timer->start();
        }
    });

    connect(combo, &QComboBox::currentIndexChanged, this, [this](int index)
    {
        audio_source = (index == 1) ? "mic" : "system";

        SaveConfiguration();

        if(analyzer != nullptr)
        {
            StopAudio();
            StartAudio();
        }
    });

    connect(check, &QCheckBox::toggled, this, [this](bool enabled)
    {
        audio_enabled = enabled;

        if(audio_combo != nullptr)
        {
            audio_combo->setEnabled(enabled);
        }

        SaveConfiguration();

        if(enabled)
        {
            StartAudio();
        }
        else
        {
            StopAudio();
            PushColor();
        }
    });

    return(panel);
}

QTabWidget* OpenRGBMagicHomePlugin::FindDevicesTab()
{
    for(QWidget* top : QApplication::topLevelWidgets())
    {
        QTabWidget* devices_tab = top->findChild<QTabWidget*>(QString("DevicesTabBar"));

        if(devices_tab != nullptr)
        {
            return(devices_tab);
        }
    }

    return(nullptr);
}

int OpenRGBMagicHomePlugin::FindPluginTabIndex(QTabWidget* devices_tab)
{
    if(devices_tab == nullptr || widget == nullptr)
    {
        return(-1);
    }

    for(int index = 0; index < devices_tab->count(); index++)
    {
        QWidget* page = devices_tab->widget(index);

        if(page != nullptr && page->isAncestorOf(widget))
        {
            return(index);
        }
    }

    return(-1);
}

int OpenRGBMagicHomePlugin::FindDeviceTabIndex(QTabWidget* devices_tab)
{
    if(devices_tab == nullptr)
    {
        return(-1);
    }

    for(int index = 0; index < devices_tab->count(); index++)
    {
        QWidget* page = devices_tab->widget(index);

        if(page == nullptr || (widget != nullptr && page->isAncestorOf(widget)))
        {
            continue;
        }

        QWidget* button = devices_tab->tabBar()->tabButton(index, QTabBar::LeftSide);

        if(button != nullptr)
        {
            for(QLabel* label : button->findChildren<QLabel*>())
            {
                if(label->text() == QString("Magic Home RGB"))
                {
                    return(index);
                }
            }
        }
    }

    /*-----------------------------------------------------*\
    | Do not guess. If the device page cannot be identified, |
    | keep the controls in the plugin tab instead of adding  |
    | them to another vendor's device page.                  |
    \*-----------------------------------------------------*/
    return(-1);
}

void OpenRGBMagicHomePlugin::HidePluginTab()
{
    if(unloaded)
    {
        return;
    }

    QTabWidget* devices_tab = FindDevicesTab();

    if(devices_tab == nullptr)
    {
        return;
    }

    int plugin_index = FindPluginTabIndex(devices_tab);

    if(plugin_index >= 0)
    {
        devices_tab->setTabVisible(plugin_index, false);
    }
}

void OpenRGBMagicHomePlugin::ShowPluginTab()
{
    if(unloaded)
    {
        return;
    }

    QTabWidget* devices_tab = FindDevicesTab();

    if(devices_tab == nullptr)
    {
        return;
    }

    int plugin_index = FindPluginTabIndex(devices_tab);

    if(plugin_index >= 0)
    {
        devices_tab->setTabVisible(plugin_index, true);
    }
}

void OpenRGBMagicHomePlugin::EmbedControls()
{
    if(unloaded || embedding)
    {
        return;
    }

    if(widget == nullptr)
    {
        widget = BuildControls();
        controls_embedded = false;
    }

    if(controls_embedded || widget == nullptr)
    {
        return;
    }

    QTabWidget* devices_tab = FindDevicesTab();

    if(devices_tab == nullptr)
    {
        return;
    }

    int plugin_index = FindPluginTabIndex(devices_tab);

    /*-----------------------------------------------------*\
    | Keep the placeholder tab hidden while the device page |
    | is not ready yet                                      |
    \*-----------------------------------------------------*/
    if(plugin_index >= 0)
    {
        devices_tab->setTabVisible(plugin_index, false);
    }

    int device_index = FindDeviceTabIndex(devices_tab);

    if(device_index < 0)
    {
        return;
    }

    embedding = true;

    QWidget* device_page = devices_tab->widget(device_index);

    if(device_page == nullptr)
    {
        embedding = false;
        return;
    }

    /*-----------------------------------------------------*\
    | Build the box detached so it is shown already filled  |
    \*-----------------------------------------------------*/
    QGroupBox* box = new QGroupBox(QString("Magic Home audio"));
    QVBoxLayout* box_layout = new QVBoxLayout(box);

    widget->setParent(box);
    box_layout->addWidget(widget);

    /*-----------------------------------------------------*\
    | The placeholder tab was hidden, which marks the widget |
    | as explicitly hidden. Clear that flag.                |
    \*-----------------------------------------------------*/
    widget->show();

    bool placed = false;

    QGridLayout* grid = qobject_cast<QGridLayout*>(device_page->layout());

    if(grid != nullptr)
    {
        int row = grid->rowCount();

        grid->addWidget(box, row, 0, 1, grid->columnCount());
        grid->setRowStretch(row, 0);
        placed = true;
    }
    else if(device_page->layout() != nullptr)
    {
        device_page->layout()->addWidget(box);
        placed = true;
    }

    if(!placed)
    {
        /*-------------------------------------------------*\
        | No layout to attach to. Drop the box and retry     |
        | later. Do not remove the placeholder tab.          |
        \*-------------------------------------------------*/
        delete box;
        widget = nullptr;

        embedding = false;
        return;
    }

    if(plugin_index >= 0)
    {
        devices_tab->removeTab(plugin_index);
    }

    controls_box      = box;
    controls_embedded = true;
    embedding         = false;

    if(plugin_api != nullptr)
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO,
                             "Magic Home: controls embedded in the device page");
    }
}

void OpenRGBMagicHomePlugin::StartAudio()
{
    if(analyzer != nullptr || device == nullptr)
    {
        return;
    }

    std::string sink_name = (audio_source == "mic") ? "@DEFAULT_SOURCE@" : "@DEFAULT_MONITOR@";

    /*-----------------------------------------------------*\
    | Take a fresh brightness snapshot for the audio thread. |
    \*-----------------------------------------------------*/
    cached_brightness = GetBrightnessPercent();

    analyzer = new AudioAnalyzer(sink_name, audio_gain,
    [this](unsigned char red, unsigned char green, unsigned char blue)
    {
        if(device != nullptr)
        {
            unsigned int brightness = cached_brightness.load();

            device->SetColor((unsigned char)(red * brightness / 100),
                             (unsigned char)(green * brightness / 100),
                             (unsigned char)(blue * brightness / 100));
        }
    },
    [this]()
    {
        /*-------------------------------------------------*\
        | Called on the audio thread. Hand the cleanup to   |
        | the GUI thread.                                   |
        \*-------------------------------------------------*/
        QMetaObject::invokeMethod(this, [this]() { HandleAudioFailure(); }, Qt::QueuedConnection);
    });

    if(analyzer->IsRunning())
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO,
                             "Magic Home: audio reactivity started on %s", audio_source.c_str());
    }
    else
    {
        plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                             "Magic Home: audio reactivity unavailable: %s", SanitizeForLog(analyzer->GetError()).c_str());

        delete analyzer;
        analyzer = nullptr;
    }
}

void OpenRGBMagicHomePlugin::HandleAudioFailure()
{
    if(analyzer == nullptr || analyzer->IsRunning())
    {
        return;
    }

    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_WARNING,
                         "Magic Home: audio reactivity stopped: %s", SanitizeForLog(analyzer->GetError()).c_str());

    StopAudio();

    /*-----------------------------------------------------*\
    | Return the light to the OpenRGB colour after the      |
    | audio worker has stopped owning it.                   |
    \*-----------------------------------------------------*/
    PushColor();
}

void OpenRGBMagicHomePlugin::StopAudio()
{
    if(analyzer == nullptr)
    {
        return;
    }

    delete analyzer;
    analyzer = nullptr;

    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO, "Magic Home: audio reactivity stopped");
}

void OpenRGBMagicHomePlugin::RunSelfTest()
{
    if(device == nullptr)
    {
        return;
    }

    /*-----------------------------------------------------*\
    | Bypass the audio guard so the test always transmits.  |
    \*-----------------------------------------------------*/
    device->SetColor(51, 0, 204);

    plugin_api->LogEntry(__FILE__, __LINE__, LOG_LEVEL_INFO,
                         "Magic Home: self test pushed colour 0x3300CC");

    /*-----------------------------------------------------*\
    | The test is one shot. Clear the switch so it does not |
    | repeat at every start.                                |
    \*-----------------------------------------------------*/
    self_test = false;
    SaveConfiguration();
}

QWidget* OpenRGBMagicHomePlugin::GetWidget()
{
    return(widget);
}

QMenu* OpenRGBMagicHomePlugin::GetTrayMenu()
{
    return(nullptr);
}

void OpenRGBMagicHomePlugin::Unload()
{
    /*-----------------------------------------------------*\
    | Refuse every later callback before releasing state.   |
    \*-----------------------------------------------------*/
    unloaded = true;

    if(save_timer != nullptr)
    {
        save_timer->stop();
    }

    if(embed_timer != nullptr)
    {
        embed_timer->stop();
    }

    StopAudio();

    if(device != nullptr)
    {
        delete device;
        device = nullptr;
    }

    if(plugin_api != nullptr && rgb_controller != nullptr)
    {
        plugin_api->UnregisterVirtualRGBControllerInThread(rgb_controller);
        plugin_api->DeleteVirtualRGBController(rgb_controller);

        rgb_controller = nullptr;
    }

    /*-----------------------------------------------------*\
    | Remove the group box that owns the embedded controls.  |
    | A widget that was never embedded stays with the host.  |
    \*-----------------------------------------------------*/
    if(controls_box != nullptr)
    {
        delete controls_box;
        controls_box = nullptr;
    }

    widget = nullptr;
    plugin_api = nullptr;
}

unsigned int OpenRGBMagicHomePlugin::GetBrightnessPercent()
{
    if(rgb_controller == nullptr)
    {
        return(100);
    }

    int active_mode = rgb_controller->GetActiveMode();

    if(active_mode < 0 || active_mode >= (int)rgb_controller->GetModeCount())
    {
        return(100);
    }

    unsigned int maximum = rgb_controller->GetModeBrightnessMax(active_mode);
    unsigned int value   = rgb_controller->GetModeBrightness(active_mode);

    if(maximum == 0)
    {
        return(100);
    }

    unsigned int percent = value * 100 / maximum;

    return(percent > 100 ? 100 : percent);
}

void OpenRGBMagicHomePlugin::PushColor()
{
    if(rgb_controller == nullptr || device == nullptr)
    {
        return;
    }

    /*-----------------------------------------------------*\
    | Read the host controller on the GUI thread and publish |
    | the result for the audio thread.                       |
    \*-----------------------------------------------------*/
    unsigned int brightness = GetBrightnessPercent();

    cached_brightness = brightness;

    /*-----------------------------------------------------*\
    | While audio reactivity runs it owns the light, so the |
    | colour from the user interface is ignored.            |
    \*-----------------------------------------------------*/
    if(analyzer != nullptr)
    {
        return;
    }

    RGBColor colour = rgb_controller->GetColor(0);

    device->SetColor((unsigned char)((colour & 0xFF) * brightness / 100),
                     (unsigned char)(((colour >> 8) & 0xFF) * brightness / 100),
                     (unsigned char)(((colour >> 16) & 0xFF) * brightness / 100));
}

void OpenRGBMagicHomePlugin::UpdateLEDsCallback(void* object_ptr)
{
    OpenRGBMagicHomePlugin* plugin = (OpenRGBMagicHomePlugin*)object_ptr;

    if(plugin != nullptr)
    {
        plugin->PushColor();
    }
}

void OpenRGBMagicHomePlugin::UpdateZoneLEDsCallback(void* object_ptr, int zone)
{
    (void)zone;
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::UpdateSingleLEDCallback(void* object_ptr, int led)
{
    (void)led;
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::UpdateModeCallback(void* object_ptr)
{
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::SaveModeCallback(void* object_ptr)
{
    UpdateLEDsCallback(object_ptr);
}

void OpenRGBMagicHomePlugin::OnProfileAboutToLoad()
{

}

void OpenRGBMagicHomePlugin::OnProfileLoad(nlohmann::json profile_data)
{
    (void)profile_data;
}

nlohmann::json OpenRGBMagicHomePlugin::OnProfileSave()
{
    nlohmann::json profile;

    profile["host"] = host;
    profile["port"] = port;

    return(profile);
}

unsigned char* OpenRGBMagicHomePlugin::OnSDKCommand(unsigned int pkt_id, unsigned char* pkt_data, unsigned int* pkt_size)
{
    (void)pkt_id;
    (void)pkt_data;
    (void)pkt_size;

    return(nullptr);
}

void OpenRGBMagicHomePlugin::ProfileManagerUpdated(unsigned int update_reason)
{
    (void)update_reason;
}

void OpenRGBMagicHomePlugin::ResourceManagerUpdated(unsigned int update_reason)
{
    (void)update_reason;

    if(unloaded)
    {
        return;
    }

    /*-----------------------------------------------------*\
    | A device list rebuild destroys the device page and    |
    | with it the embedded controls. Rebuild them.          |
    \*-----------------------------------------------------*/
    if(widget == nullptr && device != nullptr)
    {
        controls_embedded = false;
        controls_box      = nullptr;
        embed_attempts    = 0;

        if(embed_timer != nullptr)
        {
            embed_timer->start();
        }
    }
}

void OpenRGBMagicHomePlugin::SettingsManagerUpdated(unsigned int update_reason)
{
    (void)update_reason;
}
