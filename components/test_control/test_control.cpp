/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_control.h"
#include "test_control_internal.h"
#include "tester_settings.h"
#include "battery_deletion.h"
#include "battery_database.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <mutex>

#include "cJSON.h"
#include "ebc_link.h"
#include "ebct_state.h"
#include "eng_core.h"
#include "ebc_model.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

namespace test_control {
namespace {

const char *TAG = "test_control";
constexpr char STATE_GROUP[] = "tester";
constexpr char MODULE[] = "tester";
constexpr uint8_t MANUAL_BLOB_VERSION = 1;
constexpr int64_t STEP_START_TIMEOUT_US = 10 * 1000 * 1000;
constexpr time_t VALID_TIME_THRESHOLD = 1700000000;
int averaging_length;
bool initialized;

struct StoredManual {
    uint8_t version;
    ManualSettings settings;
};

struct StoredRun {
    uint8_t state;
    uint8_t step_index;
    uint16_t cycle_pass;
};

struct Averager {
    int count = 0;
    double current = 0;
    double voltage = 0;
    double capacity = 0;
    test_store::Sample last;
    bool time_valid = false;
};

std::recursive_mutex state_mutex;
bool settings_loaded;
Settings settings;
PlanStatus plan_status;
bool step_started;
bool seen_active;
int64_t step_start_us;
int64_t manual_start_deadline_us;

bool capturing;
bool plan_capture;
Averager averager;
std::atomic<test_control_persisted_sample_callback_t> persisted_sample_callback{nullptr};

bool is_complete(uint8_t mode)
{
    return mode == 0x14 || mode == 0x15 || mode == 0x16;
}

bool is_stopped(uint8_t mode)
{
    return mode == 0x00 || mode == 0x01 || mode == 0x02;
}

uint16_t hundredths(float value)
{
    return static_cast<uint16_t>(lroundf(value * 100.0f));
}

/* ---------- Persistence ----------
 * Run-time state (selections, setpoints, a running plan) lives in internal
 * memory through ebct_state; user settings (bridge, averaging, device ID)
 * go through eng_settings. */

esp_err_t save_u8(const char *key, uint8_t value)
{
    const esp_err_t err = ebct_state_write(STATE_GROUP, key, &value, sizeof(value));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot store %s: %s", key, esp_err_to_name(err));
    }
    return err;
}

esp_err_t save_str(const char *key, const std::string &value)
{
    const esp_err_t err = ebct_state_write_str(STATE_GROUP, key, value.c_str());
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot store %s: %s", key, esp_err_to_name(err));
    }
    return err;
}

std::string battery_to_json(const test_store::Battery &battery)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "label", battery.label.c_str());
    cJSON_AddStringToObject(root, "manufacturer", battery.manufacturer.c_str());
    cJSON_AddStringToObject(root, "serial", battery.serial_number.c_str());
    cJSON_AddStringToObject(root, "date", battery.manufactured_on.c_str());
    cJSON_AddStringToObject(root, "notes", battery.notes.c_str());
    char capacity[24]; /* shortest decimal form: 2.5f stays 2.5 */
    snprintf(capacity, sizeof(capacity), "%.7g", static_cast<double>(battery.nominal_capacity_ah));
    cJSON_AddNumberToObject(root, "capacity", strtod(capacity, nullptr));
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string json = text != nullptr ? text : "{}";
    cJSON_free(text);
    return json;
}

void battery_from_json(const char *text, test_store::Battery &battery)
{
    cJSON *root = cJSON_Parse(text);
    if (root == nullptr) {
        return;
    }
    auto read = [&](const char *name, std::string &out) {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
        if (cJSON_IsString(item) && item->valuestring != nullptr) {
            out = item->valuestring;
        }
    };
    read("label", battery.label);
    read("manufacturer", battery.manufacturer);
    read("serial", battery.serial_number);
    read("date", battery.manufactured_on);
    read("notes", battery.notes);
    const cJSON *capacity = cJSON_GetObjectItemCaseSensitive(root, "capacity");
    if (cJSON_IsNumber(capacity)) {
        battery.nominal_capacity_ah = capacity->valuedouble;
    }
    cJSON_Delete(root);
}

std::string read_state_string(const char *key)
{
    char *text = nullptr;
    if (ebct_state_read_str(STATE_GROUP, key, 2048, &text) != ESP_OK) {
        return "";
    }
    std::string value = text;
    free(text);
    return value;
}

void save_run_state()
{
    const StoredRun run = {static_cast<uint8_t>(plan_status.state), plan_status.step_index, plan_status.cycle_pass};
    ebct_state_write(STATE_GROUP, "run", &run, sizeof(run));
}

/* Load tester selections on first use after the shared NVS initialization. */
void ensure_settings_loaded()
{
    if (settings_loaded) {
        return;
    }
    settings_loaded = true;
    StoredManual manual = {};
    if (ebct_state_read(STATE_GROUP, "manual", &manual, sizeof(manual)) == ESP_OK &&
        manual.version == MANUAL_BLOB_VERSION) {
        settings.manual = manual.settings;
    }
    uint8_t auto_connect = 0;
    if (ebct_state_read(STATE_GROUP, "auto", &auto_connect, sizeof(auto_connect)) == ESP_OK) {
        settings.auto_connect = auto_connect != 0;
    }
    uint8_t model = 0;
    const esp_err_t model_err = ebct_state_read(STATE_GROUP, "model", &model, sizeof(model));
    ebc_model_limits_t limits;
    ebc_model_get_limits(model, &limits);
    if (model_err == ESP_OK && limits.known && limits.enabled) {
        settings.model = model;
    } else if (model_err != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "Stored tester model is invalid or unreadable; select a tester in Settings");
    }
    const std::string battery = read_state_string("battery");
    if (!battery.empty()) {
        battery_from_json(battery.c_str(), settings.battery);
    }
    settings.plan.name = read_state_string("plan_name");
    if (!test_store::plan_from_definition(read_state_string("plan"), settings.plan.steps)) {
        ESP_LOGW(TAG, "Stored test plan is invalid and was ignored");
    }
    StoredRun run = {};
    if (ebct_state_read(STATE_GROUP, "run", &run, sizeof(run)) == ESP_OK && run.state <= 4) {
        plan_status.state = static_cast<RunState>(run.state);
        plan_status.step_index = run.step_index;
        plan_status.cycle_pass = run.cycle_pass > 0 ? run.cycle_pass : 1;
    }
    if (plan_status.state == RunState::Running) {
        plan_status.state = RunState::Interrupted;
        plan_status.message = "Plan interrupted by restart.";
        ESP_LOGW(TAG, "Test plan was running before restart; marked as interrupted");
        save_run_state();
    }
    ebc_link_set_expected_model(settings.model);
    ebc_link_set_auto_connect(settings.auto_connect);
    ESP_LOGI(TAG, "Tester settings loaded (plan '%s', %u steps, auto-connect %s)", settings.plan.name.c_str(),
             static_cast<unsigned>(settings.plan.steps.size()), settings.auto_connect ? "on" : "off");
}

void save_manual()
{
    const StoredManual manual = {MANUAL_BLOB_VERSION, settings.manual};
    ebct_state_write(STATE_GROUP, "manual", &manual, sizeof(manual));
}

/* ---------- Recording ---------- */

void flush_average()
{
    if (averager.count == 0) {
        return;
    }
    test_store::Sample sample = averager.last;
    sample.current_a = static_cast<float>(averager.current / averager.count);
    sample.voltage_v = static_cast<float>(averager.voltage / averager.count);
    sample.capacity_ah = static_cast<float>(averager.capacity / averager.count);
    test_store::add_sample(sample);
    averager = {};
}

void dispatch_persisted_sample(const test_store::Sample &sample)
{
    const test_control_persisted_sample_callback_t callback = persisted_sample_callback.load();
    if (callback != nullptr) {
        callback(sample.voltage_v, sample.current_a, sample.capacity_ah);
    }
}

void add_to_average(const ebc_frame_t &frame)
{
    test_store::Sample sample;
    sample.uptime_ms = esp_timer_get_time() / 1000;
    const time_t now = time(nullptr);
    const bool time_valid = now >= VALID_TIME_THRESHOLD;
    sample.utc = time_valid ? now : 0;
    sample.mode = frame.mode;
    sample.model = frame.model;
    sample.step = plan_capture ? plan_status.step_index + 1 : 1;
    sample.cycle = plan_capture ? plan_status.cycle_pass : 1;
    sample.setpoint_1 = frame.setpoint_1;
    sample.setpoint_2 = frame.setpoint_2;
    sample.setpoint_3 = frame.setpoint_3;
    if (averager.count > 0) {
        const test_store::Sample &last = averager.last;
        const bool boundary = last.mode != sample.mode || last.model != sample.model || last.step != sample.step ||
                              last.cycle != sample.cycle || averager.time_valid != time_valid ||
                              hundredths(last.setpoint_1) != hundredths(sample.setpoint_1) ||
                              hundredths(last.setpoint_2) != hundredths(sample.setpoint_2) ||
                              hundredths(last.setpoint_3) != hundredths(sample.setpoint_3);
        if (boundary) {
            flush_average();
        }
    }
    averager.count++;
    averager.current += frame.current_a;
    averager.voltage += frame.voltage_v;
    averager.capacity += frame.capacity_ah;
    averager.last = sample;
    averager.time_valid = time_valid;
    if (averager.count >= averaging_length) {
        flush_average();
    }
}

void end_capture(const char *status, const char *notes)
{
    flush_average();
    test_store::finish_run(status, notes);
    capturing = false;
    plan_capture = false;
}

void update_capture(const ebc_frame_t &frame, bool plan_step_changed)
{
    const bool plan_running = plan_status.state == RunState::Running;
    if (!capturing && (ebc_link_mode_is_active(frame.mode) || plan_running)) {
        capturing = true;
        plan_capture = plan_running;
        averager = {};
        std::string run_id;
        const esp_err_t err = test_store::begin_run(settings.battery, plan_capture ? &settings.plan : nullptr, run_id);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Cannot start recording: %s", esp_err_to_name(err));
        }
    }
    if (!capturing) {
        return;
    }
    if (plan_capture) {
        if (plan_status.state == RunState::Running) {
            if (plan_step_changed || plan_status.step_index >= settings.plan.steps.size()) {
                return;
            }
            const test_store::PlanStep &step = settings.plan.steps[plan_status.step_index];
            if (step.mode == 5) {
                return;
            }
            if (step.mode >= 1 && step.mode <= 3) {
                static constexpr uint8_t active_modes[] = {0, 0x0A, 0x0B, 0x0C};
                if (frame.mode != active_modes[step.mode]) {
                    return;
                }
            }
            add_to_average(frame);
            return;
        }
        const char *status = plan_status.state == RunState::Complete ? "COMPLETED"
                             : plan_status.state == RunState::Failed ? "ERROR"
                                                                     : "STOPPED";
        end_capture(status, plan_status.message.empty() ? nullptr : plan_status.message.c_str());
        return;
    }
    if (ebc_link_mode_is_active(frame.mode) || !ebc_link_mode_is_idle(frame.mode)) {
        add_to_average(frame);
        return;
    }
    end_capture(is_complete(frame.mode) ? "COMPLETED" : "STOPPED", nullptr);
}

/* ---------- Plan runner ---------- */

void set_plan_state(RunState state, const std::string &message)
{
    plan_status.state = state;
    plan_status.message = message;
    ESP_LOGI(TAG, "Plan state %s: %s", run_state_name(state), message.c_str());
    save_run_state();
}

void advance_step()
{
    plan_status.step_index++;
    step_started = false;
    seen_active = false;
    if (plan_status.step_index >= settings.plan.steps.size()) {
        set_plan_state(RunState::Complete, "Plan completed successfully.");
    } else {
        save_run_state();
    }
}

void run_plan(const ebc_frame_t *frame, int64_t now)
{
    if (plan_status.state != RunState::Running) {
        return;
    }
    if (plan_status.step_index >= settings.plan.steps.size()) {
        set_plan_state(RunState::Complete, "Plan completed successfully.");
        return;
    }
    const test_store::PlanStep &step = settings.plan.steps[plan_status.step_index];
    switch (step.mode) {
    case 1:
    case 2:
    case 3: {
        if (frame == nullptr) {
            return;
        }
        if (!step_started) {
            static const uint8_t commands[] = {0, EBC_CMD_DISCHARGE_CC, EBC_CMD_DISCHARGE_CP, EBC_CMD_CHARGE_CV};
            if (ebc_link_queue_command(commands[step.mode], step.p1, step.p2, step.p3) == ESP_OK) {
                step_started = true;
                seen_active = false;
                step_start_us = now;
                plan_status.message = std::string("Step ") + std::to_string(plan_status.step_index + 1) + " (" +
                                      test_store::step_mode_name(step.mode) + ") started.";
            }
            return;
        }
        if (ebc_link_mode_is_active(frame->mode)) {
            seen_active = true;
            return;
        }
        if (!seen_active) {
            if (now - step_start_us > STEP_START_TIMEOUT_US) {
                ebc_link_queue_command(EBC_CMD_STOP, 0, 0, 0);
                set_plan_state(RunState::Failed, "The EBC did not start step " + std::to_string(plan_status.step_index + 1) +
                                                     " within 10 seconds.");
            }
            return;
        }
        if (is_complete(frame->mode)) {
            advance_step();
        } else if (is_stopped(frame->mode)) {
            set_plan_state(RunState::Failed,
                           "Step " + std::to_string(plan_status.step_index + 1) + " was stopped on the EBC.");
        }
        return;
    }
    case 4:
        if (!step_started) {
            step_started = true;
            step_start_us = now;
            plan_status.message = "Pause " + std::to_string(step.p3) + " min.";
        }
        if (now - step_start_us >= static_cast<int64_t>(step.p3) * 60 * 1000 * 1000) {
            advance_step();
        }
        return;
    case 5:
        if (plan_status.cycle_pass < step.p3) {
            plan_status.cycle_pass++;
            plan_status.step_index = 0;
            step_started = false;
            seen_active = false;
            plan_status.message = "Cycle " + std::to_string(plan_status.cycle_pass) + " of " +
                                  std::to_string(step.p3) + " started.";
            save_run_state();
        } else {
            advance_step();
        }
        return;
    default:
        ebc_link_queue_command(EBC_CMD_STOP, 0, 0, 0);
        set_plan_state(RunState::Failed, "Unknown operating mode in plan.");
        return;
    }
}

/* ---------- EBC link callbacks (run in the link task) ---------- */

void on_frame(const ebc_frame_t *frame, void *)
{
    if (frame->auxiliary) {
        return;
    }
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (settings.model == 0 ||
        !ebc_model_selection_matches(settings.model, frame->model,
                                     frame->version_known, frame->firmware_version)) {
        return;
    }
    if (resistance_test::busy()) {
        resistance_test::on_frame(*frame);
        return;
    }
    if (ebc_link_mode_is_active(frame->mode)) {
        manual_start_deadline_us = 0;
    }
    const uint8_t previous_step = plan_status.step_index;
    const uint16_t previous_cycle = plan_status.cycle_pass;
    run_plan(frame, esp_timer_get_time());
    const bool plan_step_changed = plan_capture &&
                                   (plan_status.step_index != previous_step ||
                                    plan_status.cycle_pass != previous_cycle);
    update_capture(*frame, plan_step_changed);
}

void on_connection_lost(void *)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    manual_start_deadline_us = 0;
    resistance_test::on_connection_lost();
    if (plan_status.state == RunState::Running) {
        set_plan_state(RunState::Interrupted, "Connection to EBC lost.");
    }
    if (capturing) {
        end_capture("INTERRUPTED", "Connection to EBC lost");
    }
}

void on_tick(void *)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    resistance_test::on_tick();
    if (manual_start_deadline_us && esp_timer_get_time() >= manual_start_deadline_us) {
        manual_start_deadline_us = 0;
        ESP_LOGE(TAG, "Manual command: EBC did not report an active mode within 10 seconds");
        const esp_err_t err = ebc_link_queue_command(EBC_CMD_STOP, 0, 0, 0);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Cannot queue stop after manual start timeout: %s", esp_err_to_name(err));
        }
    }
    run_plan(nullptr, esp_timer_get_time());
}

std::string check_manual_allowed()
{
    if (battery_database_check_running()) {
        return "The database is being checked. Please wait until the check has finished.";
    }
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    if (!link.connected) {
        return "The EBC is not connected.";
    }
    if (link.command_pending) {
        return "A command is still awaiting transmission.";
    }
    if (plan_status.state == RunState::Running) {
        return "A test plan is running. Please abort it first.";
    }
    if (resistance_test::busy()) {
        return "Internal resistance measurement is running. Please abort it first.";
    }
    if (manual_start_deadline_us || (link.has_frame && ebc_link_mode_is_active(link.frame.mode))) {
        return "An operation is active or starting. Please stop it first.";
    }
    return "";
}

std::string queue(uint8_t command, uint16_t p1, uint16_t p2, uint16_t p3)
{
    const esp_err_t err = ebc_link_queue_command(command, p1, p2, p3);
    if (err == ESP_ERR_INVALID_STATE) {
        return "The EBC is not connected or a command is pending.";
    }
    return err == ESP_OK ? "" : "Invalid values.";
}

bool in_range(float value, float minimum, float maximum)
{
    return std::isfinite(value) && value >= minimum && value <= maximum;
}

bool has_hundredth_precision(float value)
{
    return std::fabs(value * 100.0f - std::roundf(value * 100.0f)) < 0.0001f;
}

ebc_model_limits_t current_model_limits()
{
    ensure_settings_loaded();
    ebc_model_limits_t limits;
    ebc_model_get_limits(settings.model, &limits);
    return limits;
}

std::string validate_plan_for_model(const std::vector<test_store::PlanStep> &steps,
                                    const ebc_model_limits_t &limits)
{
    if (!limits.known) {
        return "Select and save a tester model in Settings first.";
    }
    const std::string generic_error = test_store::validate_plan(steps);
    if (!generic_error.empty()) {
        return generic_error;
    }
    for (size_t index = 0; index < steps.size(); ++index) {
        const test_store::PlanStep &step = steps[index];
        const std::string row = "Step " + std::to_string(index + 1) + ": ";
        if (step.mode == 1) {
            if (step.p1 > limits.max_discharge_current_a * 100.0f ||
                step.p2 > limits.max_discharge_voltage_v * 100.0f) {
                return row + "Discharge current or cutoff voltage exceeds the " + limits.name + " limits.";
            }
        } else if (step.mode == 2) {
            const float cutoff_voltage = step.p2 / 100.0f;
            if (step.p1 > limits.max_power_w ||
                cutoff_voltage > limits.max_discharge_voltage_v ||
                step.p1 > limits.max_discharge_current_a * cutoff_voltage) {
                return row + "Constant-power settings exceed the " + limits.name + " power, current, or voltage limits.";
            }
        } else if (step.mode == 3) {
            if (step.p1 > limits.max_charge_current_a * 100.0f ||
                step.p2 > limits.max_charge_voltage_v * 100.0f ||
                step.p3 > limits.max_charge_current_a * 100.0f || step.p3 > step.p1) {
                return row + "Charge current, voltage, or cutoff exceeds the " + limits.name + " limits.";
            }
        }
    }
    return "";
}

std::string validate_resistance_for_model(const resistance_test::Config &config,
                                          const ebc_model_limits_t &limits)
{
    if (!limits.known) {
        return "Select and save a tester model in Settings first.";
    }
    const std::string generic_error = resistance_test::validate(config);
    if (!generic_error.empty()) {
        return generic_error;
    }
    if (config.chargeCurrent > limits.max_charge_current_a ||
        config.prepCurrent > limits.max_charge_current_a ||
        config.chargeCutoff > config.chargeCurrent ||
        config.chargeVoltage > limits.max_charge_voltage_v) {
        return "Internal resistance charge settings exceed the " + std::string(limits.name) + " limits.";
    }
    if (config.cutoffVoltage > limits.max_discharge_voltage_v ||
        config.maxVoltage > limits.max_discharge_voltage_v ||
        config.maxPower > limits.max_power_w ||
        config.pulseCurrent > limits.max_discharge_current_a) {
        return "Internal resistance discharge settings exceed the " + std::string(limits.name) + " limits.";
    }
    return "";
}

} // namespace

const char *run_state_name(RunState state)
{
    switch (state) {
    case RunState::Running:
        return "running";
    case RunState::Complete:
        return "complete";
    case RunState::Interrupted:
        return "interrupted";
    case RunState::Failed:
        return "failed";
    default:
        return "idle";
    }
}

Settings get_settings()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    return settings;
}

PlanStatus get_plan_status()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    PlanStatus status = plan_status;
    if (status.state == RunState::Running && step_started) {
        status.step_elapsed_s = static_cast<uint32_t>((esp_timer_get_time() - step_start_us) / 1000000);
    }
    return status;
}

bool controls_busy()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    return resistance_test::busy() || plan_status.state == RunState::Running || manual_start_deadline_us != 0 ||
           link.command_pending ||
           (link.connected && link.has_frame && ebc_link_mode_is_active(link.frame.mode));
}

std::string start_resistance(const resistance_test::Config &config)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (controls_busy() || capturing || test_store::recorder_status().active)
        return "Another operation or recording is still active.";
    if (battery_database_check_running()) {
        return "The database is being checked. Please wait until the check has finished.";
    }
    const std::string error = validate_resistance_for_model(config, current_model_limits());
    if (!error.empty()) {
        return error;
    }
    return resistance_test::start(config, settings.battery);
}

std::string save_resistance_config(const resistance_test::Config &config)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    const std::string error = validate_resistance_for_model(config, current_model_limits());
    return error.empty() ? resistance_test::save_config(config) : error;
}

std::string abort_resistance()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    return resistance_test::abort("Measurement aborted by user.");
}

std::string set_auto_connect(bool enabled)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (settings.bridge_active) return "The PC dongle controls the tester in bridge mode.";
    if (enabled && settings.model == 0) {
        return "Select and save a tester model in Settings first.";
    }
    settings.auto_connect = enabled;
    ebc_link_set_auto_connect(enabled);
    save_u8("auto", enabled ? 1 : 0);
    return "";
}

std::string set_bridge(bool enabled)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (capturing || test_control_configuration_busy()) {
        return "Stop the operation and finish recording before changing bridge mode.";
    }
    if (eng_settings_set_bool(MODULE, "bridge", enabled) != ESP_OK) {
        return "Could not save dongle bridge setting.";
    }
    settings.bridge_enabled = enabled;
    return "";
}

std::string set_model(uint8_t model)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    ebc_model_limits_t limits;
    ebc_model_get_limits(model, &limits);
    if (!limits.known || !limits.enabled) {
        return "Unsupported tester model.";
    }
    if (model == settings.model) {
        return "";
    }
    if (controls_busy() || capturing || test_store::recorder_status().active) {
        return "The tester model cannot be changed during an operation, plan, or recording.";
    }
    const esp_err_t err = save_u8("model", model);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot store tester model: %s", esp_err_to_name(err));
        return "Could not save tester model.";
    }
    settings.model = model;
    ebc_link_set_expected_model(model);
    ESP_LOGI(TAG, "Selected %s (0x%02X)", limits.name, model);
    return "";
}

std::string connect()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (settings.model == 0) {
        return "Select and save a tester model in Settings first.";
    }
    if (controls_busy()) {
        return "Connecting is locked during an operation.";
    }
    return ebc_link_connect() == ESP_OK ? "" : "Could not establish connection.";
}

std::string disconnect()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (settings.bridge_active) return "The PC dongle controls the tester in bridge mode.";
    if (controls_busy()) {
        return "Disconnecting is locked during an operation. Please stop it first.";
    }
    settings.auto_connect = false;
    save_u8("auto", 0);
    return ebc_link_disconnect() == ESP_OK ? "" : "Disconnect failed.";
}

std::string stop()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    if (resistance_test::busy()) {
        return resistance_test::abort("Measurement aborted by stop.");
    }
    manual_start_deadline_us = 0;
    if (plan_status.state == RunState::Running) {
        set_plan_state(RunState::Interrupted, "Plan aborted by stop.");
    }
    return queue(EBC_CMD_STOP, 0, 0, 0);
}

std::string start_charge(float current_a, float voltage_v, float cutoff_a)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    const ebc_model_limits_t limits = current_model_limits();
    if (!in_range(current_a, 0.01f, limits.max_charge_current_a) ||
        !in_range(voltage_v, 0.01f, limits.max_charge_voltage_v) ||
        !in_range(cutoff_a, 0.01f, limits.max_charge_current_a) || cutoff_a > current_a ||
        !has_hundredth_precision(current_a) || !has_hundredth_precision(voltage_v) ||
        !has_hundredth_precision(cutoff_a)) {
        char text[200];
        snprintf(text, sizeof(text),
                 "Charge current/cutoff must be 0.01 A or more and no greater than the requested current or %s "
                 "limit; charge voltage must be 0.01–%.2f V.",
                 limits.name, static_cast<double>(limits.max_charge_voltage_v));
        return text;
    }
    std::string error = check_manual_allowed();
    if (error.empty()) {
        error = queue(EBC_CMD_CHARGE_CV, hundredths(current_a), hundredths(voltage_v), hundredths(cutoff_a));
    }
    if (error.empty()) {
        settings.manual.charge_current_a = current_a;
        manual_start_deadline_us = esp_timer_get_time() + STEP_START_TIMEOUT_US;
        settings.manual.charge_voltage_v = voltage_v;
        settings.manual.charge_cutoff_a = cutoff_a;
        save_manual();
    }
    return error;
}

std::string start_discharge_cc(float current_a, float cutoff_v, uint16_t minutes)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    const ebc_model_limits_t limits = current_model_limits();
    if (!in_range(current_a, 0.01f, limits.max_discharge_current_a) ||
        !in_range(cutoff_v, 0.01f, limits.max_discharge_voltage_v) || minutes > 239) {
        return "Discharge current or cutoff voltage exceeds the " + std::string(limits.name) +
               " limits; time must be 0–239 min.";
    }
    if (!has_hundredth_precision(current_a) || !has_hundredth_precision(cutoff_v)) {
        return "Discharge current and cutoff voltage must use 0.01-unit increments.";
    }
    std::string error = check_manual_allowed();
    if (error.empty()) {
        error = queue(EBC_CMD_DISCHARGE_CC, hundredths(current_a), hundredths(cutoff_v), minutes);
    }
    if (error.empty()) {
        settings.manual.discharge_current_a = current_a;
        manual_start_deadline_us = esp_timer_get_time() + STEP_START_TIMEOUT_US;
        settings.manual.discharge_cutoff_v = cutoff_v;
        settings.manual.discharge_minutes = minutes;
        save_manual();
    }
    return error;
}

std::string start_discharge_cp(float power_w, float cutoff_v, uint16_t minutes)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    const ebc_model_limits_t limits = current_model_limits();
    if (!in_range(power_w, 1.0f, limits.max_power_w) ||
        std::fabs(power_w - std::roundf(power_w)) > 0.0001f ||
        !in_range(cutoff_v, 0.01f, limits.max_discharge_voltage_v) || minutes > 239 ||
        !has_hundredth_precision(cutoff_v) ||
        power_w > limits.max_discharge_current_a * cutoff_v) {
        return "Constant-power settings exceed the " + std::string(limits.name) +
               " power, current, or voltage limits; time must be 0–239 min.";
    }
    std::string error = check_manual_allowed();
    if (error.empty()) {
        error = queue(EBC_CMD_DISCHARGE_CP, static_cast<uint16_t>(lroundf(power_w)), hundredths(cutoff_v), minutes);
    }
    if (error.empty()) {
        settings.manual.power_w = power_w;
        manual_start_deadline_us = esp_timer_get_time() + STEP_START_TIMEOUT_US;
        settings.manual.power_cutoff_v = cutoff_v;
        settings.manual.power_minutes = minutes;
        save_manual();
    }
    return error;
}

std::string set_battery(const test_store::Battery &battery)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (capturing || resistance_test::busy()) {
        return "The battery cannot be changed during recording.";
    }
    settings.battery = battery;
    const std::string json = battery_to_json(battery);
    save_str("battery", json);
    return "";
}

std::string delete_battery(const std::string &label)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (capturing || resistance_test::busy() || test_store::recorder_status().active ||
        manual_start_deadline_us != 0 || plan_status.state == RunState::Running) {
        return "The battery cannot be deleted during recording.";
    }
    if (label.empty() || label != settings.battery.label) {
        return "The current battery changed. Reload it before deleting.";
    }
    int result = SQLITE_OK;
    struct Context { const std::string &label; int &result; } context{label, result};
    const esp_err_t err = battery_database_execute([](sqlite3 *database, void *arg) {
        auto *context = static_cast<Context *>(arg);
        context->result = delete_unused_battery(database, context->label.c_str());
        if (context->result != SQLITE_OK) {
            ESP_LOGW(TAG, "Cannot delete battery: SQLite %d (%s)",
                     context->result, sqlite3_errmsg(database));
            return ESP_FAIL;
        }
        return ESP_OK;
    }, &context, pdMS_TO_TICKS(5000));
    if ((result & 0xff) == SQLITE_CONSTRAINT) {
        return "Battery has test runs. Delete them in test run management first.";
    }
    if (result == SQLITE_NOTFOUND) return "Battery not found in the SD database.";
    if (err != ESP_OK) return "Could not delete battery from the SD database.";

    settings.battery = {};
    const esp_err_t stored = save_str("battery", "{}");
    if (stored != ESP_OK) {
        ESP_LOGE(TAG, "Battery deleted but selection persistence failed: %s", esp_err_to_name(stored));
        return "Battery deleted, but clearing the saved selection failed. Apply an empty battery before restarting.";
    }
    return "";
}

std::string rename_battery(const std::string &old_label, const std::string &new_label)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (capturing || resistance_test::busy() || test_store::recorder_status().active ||
        manual_start_deadline_us != 0 || plan_status.state == RunState::Running) {
        return "The battery cannot be renamed during recording.";
    }
    if (old_label.empty() || new_label.empty()) {
        return "A battery label is required.";
    }
    if (old_label == new_label) {
        return "";
    }
    if (old_label != settings.battery.label) {
        return "The current battery changed. Reload it before renaming.";
    }
    int result = SQLITE_OK;
    struct Context {
        const std::string &old_label;
        const std::string &new_label;
        int &result;
    } context{old_label, new_label, result};
    const esp_err_t err = battery_database_execute([](sqlite3 *database, void *arg) {
        auto *context = static_cast<Context *>(arg);
        context->result = rename_battery_label(database,
                                               context->old_label.c_str(),
                                               context->new_label.c_str());
        if (context->result != SQLITE_OK) {
            ESP_LOGW(TAG, "Cannot rename battery: SQLite %d (%s)",
                     context->result, sqlite3_errmsg(database));
            return ESP_FAIL;
        }
        return ESP_OK;
    }, &context, pdMS_TO_TICKS(5000));
    if ((result & 0xff) == SQLITE_CONSTRAINT) {
        return "Battery label already exists in the SD database.";
    }
    if (result == SQLITE_NOTFOUND) {
        return "Battery not found in the SD database.";
    }
    if (err != ESP_OK) {
        return "Could not rename battery in the SD database.";
    }
    return "";
}

std::string set_plan(const test_store::Plan &plan)
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (!plan.steps.empty()) {
        const std::string error = validate_plan_for_model(plan.steps, current_model_limits());
        if (!error.empty()) {
            return error;
        }
    }
    if (plan_status.state == RunState::Running) {
        return "The plan cannot be changed while it is running.";
    }
    settings.plan = plan;
    const std::string definition = test_store::plan_to_definition(plan.steps);
    if (save_str("plan_name", plan.name) == ESP_OK) {
        save_str("plan", definition);
    }
    return "";
}

std::string start_plan()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    ensure_settings_loaded();
    if (plan_status.state == RunState::Running) {
        return "The plan is already running.";
    }
    if (battery_database_check_running()) {
        return "The database is being checked. Please wait until the check has finished.";
    }
    if (plan_status.state == RunState::Interrupted) {
        return "The plan was interrupted. Please reset it first.";
    }
    if (controls_busy()) {
        return "An operation is active or a command is pending. Please stop it first.";
    }
    if (settings.battery.label.empty()) {
        return "Please select a battery first.";
    }
    const std::string error = validate_plan_for_model(settings.plan.steps, current_model_limits());
    if (!error.empty()) {
        return error;
    }
    if (settings.plan.name.empty()) {
        return "Please give the plan a name.";
    }
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    if (!link.connected || !link.has_frame) {
        return "The EBC is not connected.";
    }
    if (!ebc_link_mode_is_idle(link.frame.mode)) {
        return "The EBC is not ready (is a manual test still running?).";
    }
    if (capturing) {
        end_capture("STOPPED", nullptr);
    }
    plan_status = {};
    plan_status.state = RunState::Running;
    step_started = false;
    seen_active = false;
    set_plan_state(RunState::Running, "Plan started.");
    return "";
}

std::string abort_plan()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    if (plan_status.state != RunState::Running) {
        return "No plan is running.";
    }
    set_plan_state(RunState::Interrupted, "Plan aborted.");
    ebc_link_queue_command(EBC_CMD_STOP, 0, 0, 0);
    return "";
}

std::string reset_plan()
{
    std::lock_guard<std::recursive_mutex> guard(state_mutex);
    if (plan_status.state == RunState::Running) {
        return "A running plan must be aborted first.";
    }
    plan_status = {};
    step_started = false;
    seen_active = false;
    save_run_state();
    return "";
}

} // namespace test_control

namespace test_control {
namespace {

esp_err_t tester_init()
{
    return eng_settings_register(MODULE, ebct_tester_settings, ebct_tester_settings_count);
}

esp_err_t tester_start()
{
    averaging_length = eng_settings_get_int(MODULE, "averaging");
    char device_id[65];
    eng_settings_get_str(MODULE, "device_id", device_id, sizeof(device_id));
    esp_err_t err = battery_database_init();
    if (err == ESP_OK) {
        err = test_store_init(device_id);
    }
    if (err == ESP_OK) {
        test_store::set_sample_written_callback(dispatch_persisted_sample);
        const ebc_link_listener_t listener = {
            .on_frame = on_frame,
            .on_connection_lost = on_connection_lost,
            .on_tick = on_tick,
            .context = nullptr,
        };
        settings.bridge_enabled = eng_settings_get_bool(MODULE, "bridge");
        settings.bridge_active = settings.bridge_enabled;
        ebc_link_uart_t tester_uart;
        ebc_link_uart_t dongle_uart;
        ebct_tester_uarts(&tester_uart, &dongle_uart);
        err = ebc_link_init(&listener, settings.bridge_active, &tester_uart, &dongle_uart);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Tester control start failed: %s", esp_err_to_name(err));
        return err;
    }
    {
        std::lock_guard<std::recursive_mutex> guard(state_mutex);
        ensure_settings_loaded();
    }
    initialized = true;
    return ESP_OK;
}

void on_setting_changed(void *, esp_event_base_t, int32_t, void *data)
{
    const auto *changed = static_cast<const eng_event_setting_t *>(data);
    if (std::strcmp(changed->module, MODULE) == 0 && std::strcmp(changed->key, "averaging") == 0) {
        std::lock_guard<std::recursive_mutex> guard(state_mutex);
        averaging_length = eng_settings_get_int(MODULE, "averaging");
    }
}

void tester_describe(eng_status_t *status)
{
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    if (settings.bridge_active) {
        eng_status_add(status, "Mode", "%s", "bridge");
        return;
    }
    eng_status_add(status, "Tester", "%s", link.has_model && link.model_name ? link.model_name : "-");
    eng_status_add(status, "Connection", "%s", link.connected ? "connected" : "disconnected");
    if (link.has_frame) {
        eng_status_add(status, "Voltage", "%.3f V", link.frame.voltage_v);
        eng_status_add(status, "Current", "%.2f A", link.frame.current_a);
    }
    eng_status_add(status, "Frames", "%lu / %lu", (unsigned long)link.frames_ok, (unsigned long)link.frames_bad);
    eng_status_add(status, "Test plan", "%s", run_state_name(plan_status.state));
    eng_status_add(status, "Database", "%s", battery_database_is_ready() ? "ready" : "unavailable");
}

esp_err_t tester_start_with_events()
{
    const esp_err_t err = tester_start();
    if (err == ESP_OK) {
        esp_event_handler_register(ENG_EVENT, ENG_EVENT_SETTING_CHANGED, on_setting_changed, nullptr);
    }
    return err;
}

const char *const tester_deps[] = {"storage", nullptr};

eng_module_t tester_module = {
    .name = "tester",
    .title = "EBC tester",
    .depends = tester_deps,
    .init = tester_init,
    .start = tester_start_with_events,
    .stop = nullptr,
    .describe = tester_describe,
    .can_disable = false,
    .off_by_default = false,
    .hardware = true, /* UARTs: waits for the hardware setup in the maker mode */
    .pins = ebct_tester_pins,
    .next_registered = nullptr,
    .state = ENG_MODULE_REGISTERED,
    .error = ESP_OK,
};
ENG_MODULE_REGISTER(tester_module);

} // namespace
} // namespace test_control

extern "C" bool test_control_configuration_busy(void)
{
    using namespace test_control;
    if (!initialized) return false;
    const auto recorder = test_store::recorder_status();
    return controls_busy() || recorder.active || recorder.samples_pending != 0;
}

extern "C" bool test_control_automatic_operation_running(void)
{
    std::lock_guard<std::recursive_mutex> guard(test_control::state_mutex);
    return test_control::plan_status.state == test_control::RunState::Running;
}

extern "C" void test_control_set_persisted_sample_callback(
    test_control_persisted_sample_callback_t callback)
{
    test_control::persisted_sample_callback.store(callback);
}

extern "C" void test_control_handle_mqtt_command(const char *command, const char *value)
{
    if (command == nullptr) {
        return;
    }

    std::string error;
    if (std::strcmp(command, "start_plan") == 0) {
        error = test_control::start_plan();
    } else if (std::strcmp(command, "stop") == 0) {
        error = test_control::stop();
    } else if (std::strcmp(command, "abort") == 0) {
        if (test_control::get_plan_status().state == test_control::RunState::Running) {
            error = test_control::abort_plan();
        } else {
            error = test_control::abort_resistance();
        }
    } else if (std::strcmp(command, "select_plan") == 0 ||
               std::strcmp(command, "select_battery") == 0) {
        if (value == nullptr || value[0] == '\0' || std::strlen(value) > 64) {
            error = "Invalid selection name.";
        } else {
            for (const unsigned char ch : std::string(value)) {
                if (ch < 0x20 || ch == 0x7f) {
                    error = "Invalid selection name.";
                    break;
                }
            }
        }
        if (error.empty() && std::strcmp(command, "select_plan") == 0) {
            test_store::Plan plan;
            const esp_err_t err = test_store::load_plan(value, plan);
            if (err == ESP_OK) {
                error = test_control::set_plan(plan);
            } else {
                error = err == ESP_ERR_NOT_FOUND ? "Plan not found." : "Plan database unavailable.";
            }
        } else if (error.empty()) {
            test_store::Battery battery;
            const esp_err_t err = test_store::load_battery(value, battery);
            if (err == ESP_OK) {
                error = test_control::set_battery(battery);
            } else {
                error = err == ESP_ERR_NOT_FOUND ? "Battery not found." : "Battery database unavailable.";
            }
        }
    } else {
        return;
    }

    if (!error.empty()) {
        ESP_LOGD("test_control", "MQTT command rejected: %s", error.c_str());
    }
}
