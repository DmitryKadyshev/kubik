#include "ui_text.h"
#include <stdatomic.h>

static const char *const k_en[STR_COUNT] = {
    [STR_NOT_HEARD] = "Didn’t catch that",
    [STR_TRY_AGAIN] = "Try again",
    [STR_NO_ANSWER] = "No answer",
    [STR_OPENCLAW_OFFLINE] = "Agent offline",
    [STR_WAITING_FOR_TIME] = "Waiting for network time",
    [STR_HOLD_TO_TALK] = "Hold the button to talk",
    [STR_ADD_TO_OPENCLAW] = "Connect agent adapter",
    [STR_NOT_ALLOWED] = "Not allowed",
    [STR_SERVER_KEY_CHANGED] = "Server key changed",
    [STR_LISTENING] = "Listening",
    [STR_PAUSE_TO_SEND] = "Pause to send",
    [STR_TAP_TO_SEND] = "Press again to send",
    [STR_THINKING] = "Thinking",
    [STR_CONNECTED] = "Connected",
    [STR_PAIRED] = "Paired",
    [STR_STOPPED] = "Stopped",
    [STR_VOLUME] = "Volume",
    [STR_SETUP_CLOSED] = "Setup closed",
    [STR_WORKING] = "Working",
    [STR_USING_TOOLS] = "Using tools",
    [STR_CODING] = "Coding",
    [STR_BROWSING] = "Browsing",
    [STR_DEPLOYING] = "Deploying",
    [STR_BUILDING] = "Building",
    [STR_COMPACTING] = "Tidying memory",
    [STR_STILL_WORKING] = "Still working",
    [STR_TURNING_OFF] = "Turning off",
    [STR_POWER_OFF] = "Power off",
    [STR_RESET] = "Reset",
};

static const char *const k_ru[STR_COUNT] = {
    [STR_NOT_HEARD] = "Не расслышал",
    [STR_TRY_AGAIN] = "Попробуйте ещё",
    [STR_NO_ANSWER] = "Нет ответа",
    [STR_OPENCLAW_OFFLINE] = "Агент недоступен",
    [STR_WAITING_FOR_TIME] = "Жду время сети",
    [STR_HOLD_TO_TALK] = "Удерживайте кнопку",
    [STR_ADD_TO_OPENCLAW] = "Подключите адаптер",
    [STR_NOT_ALLOWED] = "Нет доступа",
    [STR_SERVER_KEY_CHANGED] = "Ключ изменён",
    [STR_LISTENING] = "Слушаю",
    [STR_PAUSE_TO_SEND] = "Пауза для отправки",
    [STR_TAP_TO_SEND] = "Нажмите ещё раз",
    [STR_THINKING] = "Думаю",
    [STR_CONNECTED] = "Подключён",
    [STR_PAIRED] = "Привязан",
    [STR_STOPPED] = "Остановлено",
    [STR_VOLUME] = "Громкость",
    [STR_SETUP_CLOSED] = "Настройки закрыты",
    [STR_WORKING] = "Работаю",
    [STR_USING_TOOLS] = "Инструменты",
    [STR_CODING] = "Пишу код",
    [STR_BROWSING] = "Ищу в сети",
    [STR_DEPLOYING] = "Развёртываю",
    [STR_BUILDING] = "Собираю",
    [STR_COMPACTING] = "Сжимаю контекст",
    [STR_STILL_WORKING] = "Ещё работаю",
    [STR_TURNING_OFF] = "Выключаюсь",
    [STR_POWER_OFF] = "Выкл.",
    [STR_RESET] = "Сброс",
};
static atomic_int language = UI_LANG_EN;
void ui_set_language(ui_language_t value) { atomic_store(&language,value==UI_LANG_RU?UI_LANG_RU:UI_LANG_EN); }
ui_language_t ui_language(void) { return (ui_language_t)atomic_load(&language); }
const char *ui_local(const char *en, const char *ru) { return ui_language()==UI_LANG_RU?ru:en; }
const char *str(str_id_t id) {
    if ((unsigned)id >= STR_COUNT) return "";
    if (ui_language()==UI_LANG_RU && k_ru[id]) return k_ru[id];
    return k_en[id]?k_en[id]:"";
}
