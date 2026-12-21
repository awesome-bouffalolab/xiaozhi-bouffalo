#include <atomic>
#include <mutex>
#include <esp_compat_time.h>
#include <esp_lvgl_port.h>
#include <esp_log.h>
#include <freertos/task.h>
#include "application.h"
#include "bl_net_time.h"
#include "board_display.h"
#include "cloud.h"
#include "port.h"
#include "wifi_board.h"

extern "C" bool LoadResources(void);
AudioCodec* BoardAudioCodec();

namespace {
constexpr const char* tag = "xiaozhi";
// The Chinese UI is shown in China Standard Time. This only shifts displayed
// civil time; UTC remains authoritative for SNTP, certificates and OTA.
constexpr int kDisplayUtcOffsetMinutes = 8 * 60;
StackType_t stack[4096] __attribute__((section(".psram_noinit.board"), aligned(16)));
StaticTask_t control;
class StandaloneBoard final : public WifiBoard {
public:
 StandaloneBoard(){
    bl_local_time_set_utc_offset_minutes(kDisplayUtcOffsetMinutes);
    ESP_ERROR_CHECK(StartBoardDisplay() ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(lvgl_port_lock(0) ? ESP_OK : ESP_FAIL);
    bool ok=LoadResources();
    lvgl_port_unlock();
    ESP_ERROR_CHECK(ok ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(bl_lvgl_port_refresh(5000));
    ESP_ERROR_CHECK(prepare_audio() ? ESP_OK : ESP_FAIL);
 }
 Display* GetDisplay() override {return BoardDisplay();}
 AudioCodec* GetAudioCodec() override {return BoardAudioCodec();}
 void SetPowerSaveLevel(PowerSaveLevel) override {} // keep BL616CL fully awake
 void StartNetwork() override {
    ESP_ERROR_CHECK(xTaskCreateStatic([](void* self){static_cast<StandaloneBoard*>(self)->Run();},
        "board_ctrl",sizeof(stack)/sizeof(*stack),this,4,stack,&control) ? ESP_OK : ESP_FAIL);
    WifiBoard::StartNetwork();
 }
 void SetNetworkEventCallback(NetworkEventCallback callback) override {
    notify_=std::move(callback);
    WifiBoard::SetNetworkEventCallback([this](NetworkEvent event,const std::string& data){
        std::lock_guard lock(mutex_);
        if(event==NetworkEvent::Connected){
            ++epoch_;
            ip_=true;
            lost_=false;
            ssid_=data;
            return; // deliver only once a valid UTC clock is available for TLS
        }
        if(event==NetworkEvent::Disconnected || event==NetworkEvent::WifiConfigModeEnter){
            if(ip_ && event==NetworkEvent::Disconnected){
                auto state=Application::GetInstance().GetDeviceState();
                resume_=resume_ || state==kDeviceStateListening || state==kDeviceStateSpeaking || state==kDeviceStateConnecting;
                lost_=true;
                lost_at_=xTaskGetTickCount();
            }
            if(event==NetworkEvent::WifiConfigModeEnter){
                lost_=false;
                resume_=true;
                ESP_LOGI(tag,"Wi-Fi setup: http://192.168.4.1/");
            }
            ++epoch_;
            ip_=false;
            session.connected=false;
            allow_capture(false);
        }
        notify_(event,data);
    });
 }
private:
 // No button on this board. Issue the same toggle as a button press once
 // after activation. A normal return to idle must never re-open the mic.
 void Run(){
    auto& app=Application::GetInstance();
    for(;;){
        vTaskDelay(pdMS_TO_TICKS(200));
        std::unique_lock lock(mutex_);
        if(!ip_){
            if(lost_ && xTaskGetTickCount()-lost_at_ >= pdMS_TO_TICKS(60000)){
                auto s=app.GetDeviceState();
                if(s==kDeviceStateIdle || s==kDeviceStateListening || s==kDeviceStateSpeaking || s==kDeviceStateStarting){
                    lost_=false;
                    lock.unlock();
                    EnterWifiConfigMode();
                }
            }
            continue;
        }
        if(!session.connected){
            auto epoch=epoch_;
            lock.unlock();
            if(bl_net_time_sync(20000)!=ESP_OK){
                ESP_LOGW(tag,"Waiting for network time");
                vTaskDelay(pdMS_TO_TICKS(3000));
                continue;
            }
            lock.lock();
            if(epoch!=epoch_)continue;
            session.connected=true;
            ESP_LOGI(tag,"IP and UTC ready");
            notify_(NetworkEvent::Connected,ssid_);
        }
        if(resume_ && !session.failed && session.route && app.GetDeviceState()==kDeviceStateIdle){
            resume_=false;
            ESP_LOGI(tag,"Starting conversation");
            allow_capture(true);
            app.ToggleChatState();
        }
    }
 }
 NetworkEventCallback notify_;
 std::mutex mutex_;
 std::string ssid_;
 bool ip_=false,lost_=false,resume_=true;
 unsigned epoch_=0;
 TickType_t lost_at_=0;
};
}
DECLARE_BOARD(StandaloneBoard)
