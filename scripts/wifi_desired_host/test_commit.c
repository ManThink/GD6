#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define WIFI_DESIRED_HOST_TEST 1
#include "wifi_desired_priv.h"
#include "parson.h"

static int g_fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static void write_file(const char *path, const char *body)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fputs(body, f);
    fclose(f);
}

static const char *k_office =
    "{\n"
    "  \"wifi_enabled\": true,\n"
    "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 1, \"max_connections\": 4},\n"
    "  \"wifi_sta\": {\"enabled\": false, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
    "}\n";

static wifi_desired_scene_t scene_started(void)
{
    wifi_desired_scene_t s;
    memset(&s, 0, sizeof(s));
    s.stack_up = true;
    s.softap_started = true;
    s.defer_pending = false;
    return s;
}

static wifi_desired_scene_t scene_softap_down(void)
{
    wifi_desired_scene_t s = scene_started();
    s.softap_started = false;
    return s;
}

static esp_err_t commit_at(const wifi_desired_patch_t *p,
                           wifi_desired_scene_t scene,
                           wifi_desired_state_t *st,
                           wifi_desired_view_t *view,
                           wifi_desired_verdict_t *verdict)
{
    return wifi_desired_commit(p, &scene, st, view, verdict);
}

static void test_missing_file_empty_patch_uses_defaults(void)
{
    const char *path = "wifi_desired_missing.json";
    remove(path);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    wifi_desired_state_t st;
    memset(&st, 0, sizeof(st));
    wifi_desired_view_t view;
    memset(&view, 0, sizeof(view));
    wifi_desired_verdict_t verdict;
    memset(&verdict, 0, sizeof(verdict));

    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit missing file");
    expect(st.rf_enabled == true, "default radio on");
    expect(strcmp(st.password, "lgw12345678") == 0, "default Soft-AP password");
    expect(st.channel == 1, "default channel");
    expect(st.max_connections == 4, "default max_conn");
    expect(st.sta_enabled == false, "default STA off");
    expect(st.sta_ssid[0] == '\0', "default STA ssid empty");
    expect(verdict.kind == WIFI_PLAN_UNCHANGED, "empty patch is UNCHANGED");
    expect(verdict.action == WIFI_VERDICT_IDLE, "empty patch is IDLE");
    remove(path);
}

static void test_enable_sta_with_stored_ssid_is_sta_now(void)
{
    const char *path = "wifi_desired_office.json";
    remove("global_conf.json");
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_enabled = true;
    p.sta.enabled = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit enable STA");
    expect(st.sta_enabled == true, "STA 启用 written");
    expect(strcmp(st.sta_ssid, "Office") == 0, "STA ssid kept");
    expect(strcmp(st.sta_password, "office-pw") == 0, "STA password kept");
    expect(verdict.kind == WIFI_PLAN_STA_NOW, "kind STA_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "STA 启用 is APPLY_NOW");
    expect(verdict.defer_fate == WIFI_DEFER_UNCHANGED, "no pending stays UNCHANGED");

    wifi_desired_view_t v;
    expect(wifi_desired_get(&v) == ESP_OK, "get after enable");
    expect(v.sta.enabled == true, "view STA enabled");
    expect(strcmp(v.sta.ssid, "Office") == 0, "view STA ssid");
    expect(v.sta.password_set == true, "view STA password_set");
    expect(v.password_set == true, "view Soft-AP password_set");
    expect(v.rf_enabled == true, "view radio");
    expect(strcmp(v.ssid, "LGW-Config") == 0, "view Soft-AP SSID fallback");
    expect(v.channel == 1, "view channel");
    expect(v.max_connections == 4, "view max_conn");

    JSON_Value *root = json_parse_file(path);
    expect(root != NULL, "persist file readable");
    if (root) {
        JSON_Object *obj = json_value_get_object(root);
        JSON_Object *sta = obj ? json_object_get_object(obj, "wifi_sta") : NULL;
        JSON_Object *ap = obj ? json_object_get_object(obj, "wifi_ap") : NULL;
        expect(obj && json_object_get_boolean(obj, "wifi_enabled") == 1, "file radio on");
        expect(sta && json_object_get_boolean(sta, "enabled") == 1, "file STA enabled");
        expect(sta && strcmp(json_object_get_string(sta, "ssid"), "Office") == 0,
               "file STA ssid");
        expect(sta && strcmp(json_object_get_string(sta, "password"), "office-pw") == 0,
               "file STA password");
        expect(ap && json_object_get_string(ap, "ssid") == NULL, "file has no Soft-AP ssid");
        expect(ap && strcmp(json_object_get_string(ap, "password"), "ap-secret") == 0,
               "file Soft-AP password");
        json_value_free(root);
    }
    remove(path);
}

static void test_empty_password_keeps_stored(void)
{
    const char *path = "wifi_desired_empty_pw.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_password = true;
    p.sta.password[0] = '\0';
    p.has_password = true;
    p.password[0] = '\0';

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit empty passwords");
    expect(strcmp(st.sta_password, "office-pw") == 0, "STA password not wiped");
    expect(strcmp(st.password, "ap-secret") == 0, "Soft-AP password not wiped");
    remove(path);
}

static void test_omit_sta_enabled_keeps_enabled(void)
{
    const char *path = "wifi_desired_omit_en.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_ssid = true;
    strncpy(p.sta.ssid, "NewNet", sizeof(p.sta.ssid) - 1);

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit omit enabled");
    expect(st.sta_enabled == false, "STA 启用 kept false");
    expect(strcmp(st.sta_ssid, "NewNet") == 0, "ssid updated");
    remove(path);
}

static void test_no_sta_object_leaves_sta_and_verdict(void)
{
    const char *path = "wifi_desired_no_sta.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_channel = true;
    p.channel = 6;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit channel only");
    expect(st.sta_enabled == false, "STA untouched");
    expect(strcmp(st.sta_ssid, "Office") == 0, "STA ssid untouched");
    expect(st.channel == 6, "channel written");
    expect(verdict.kind == WIFI_PLAN_SOFTAP_DEFER, "channel change is Soft-AP kind");
    expect(verdict.action == WIFI_VERDICT_APPLY_DEFER,
           "Soft-AP started defers channel change");
    remove(path);
}

static void test_empty_sta_object_does_not_change_creds(void)
{
    const char *path = "wifi_desired_empty_sta.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit empty sta");
    expect(st.sta_enabled == false, "empty sta keeps enable");
    expect(strcmp(st.sta_ssid, "Office") == 0, "empty sta keeps ssid");
    expect(verdict.kind == WIFI_PLAN_UNCHANGED, "empty sta no STA plan");
    expect(verdict.action == WIFI_VERDICT_IDLE, "empty sta is IDLE");
    remove(path);
}

static void test_radio_off_and_on_verdicts(void)
{
    const char *path = "wifi_desired_radio.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = false;
    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit radio off");
    expect(st.rf_enabled == false, "radio off persisted");
    expect(verdict.kind == WIFI_PLAN_RF_OFF_DEFER, "radio off is RF_OFF kind");
    expect(verdict.action == WIFI_VERDICT_APPLY_DEFER, "Soft-AP started defers radio off");

    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = true;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit radio on");
    expect(st.rf_enabled == true, "radio on persisted");
    expect(verdict.kind == WIFI_PLAN_RF_ON_NOW, "radio on is RF_ON kind");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "radio on is APPLY_NOW");
    remove(path);
}

static void test_replace_store_can_clear_sta_patch_cannot(void)
{
    const char *path = "wifi_desired_replace.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_ssid = true;
    p.sta.ssid[0] = '\0';
    p.sta.has_password = true;
    p.sta.password[0] = '\0';
    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "empty creds patch");
    expect(strcmp(st.sta_ssid, "Office") == 0, "patch cannot forget ssid");

    const char *factory =
        "{\"wifi_enabled\":true,\"wifi_ap\":{\"password\":\"wifi!0804\",\"channel\":1,\"max_connections\":4},"
        "\"wifi_sta\":{\"enabled\":false,\"ssid\":\"\",\"password\":\"\"}}";
    expect(wifi_desired_replace_store(factory, strlen(factory)) == ESP_OK, "replace store");
    wifi_desired_view_t v;
    expect(wifi_desired_get(&v) == ESP_OK, "get after replace");
    expect(v.sta.ssid[0] == '\0', "replace cleared ssid");
    expect(v.sta.password_set == false, "replace cleared password");
    remove(path);
}

static void test_empty_sta_when_already_enabled_is_unchanged(void)
{
    const char *path = "wifi_desired_sta_on.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": true,\n"
               "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 1, \"max_connections\": 4},\n"
               "  \"wifi_sta\": {\"enabled\": true, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit empty sta while on");
    expect(st.sta_enabled == true, "already-on STA stays on");
    expect(strcmp(st.sta_ssid, "Office") == 0, "already-on ssid kept");
    expect(verdict.kind == WIFI_PLAN_UNCHANGED, "empty sta object is UNCHANGED");
    expect(verdict.action == WIFI_VERDICT_IDLE, "empty sta object is IDLE");
    remove(path);
}

static void test_explicit_enable_already_on_is_sta_now(void)
{
    const char *path = "wifi_desired_reenable.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": true,\n"
               "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 1, \"max_connections\": 4},\n"
               "  \"wifi_sta\": {\"enabled\": true, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_enabled = true;
    p.sta.enabled = true;
    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit re-enable");
    expect(st.sta_enabled == true, "STA stays enabled");
    expect(verdict.kind == WIFI_PLAN_STA_NOW, "explicit enabled true is STA_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "explicit enable is APPLY_NOW");
    remove(path);
}

static void test_disable_sta_keeps_creds_and_is_sta_now(void)
{
    const char *path = "wifi_desired_disable.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": true,\n"
               "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 1, \"max_connections\": 4},\n"
               "  \"wifi_sta\": {\"enabled\": true, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_enabled = true;
    p.sta.enabled = false;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit disable STA");
    expect(st.sta_enabled == false, "STA 启用 cleared");
    expect(strcmp(st.sta_ssid, "Office") == 0, "disable keeps ssid");
    expect(strcmp(st.sta_password, "office-pw") == 0, "disable keeps password");
    expect(verdict.kind == WIFI_PLAN_STA_NOW, "disable STA still STA_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "disable STA is APPLY_NOW");
    remove(path);
}

static void test_view_softap_ssid_from_gateway_id(void)
{
    const char *path = "wifi_desired_gid.json";
    const char *gid_path = "global_conf.json";
    write_file(path, k_office);
    write_file(gid_path,
               "{\"gateway_conf\":{\"gateway_ID\":\"aabbccddeeff0011\"}}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_view_t v;
    expect(wifi_desired_get(&v) == ESP_OK, "get with GatewayID");
    expect(strcmp(v.ssid, "GD6-AABBCCDDEEFF0011") == 0, "view Soft-AP SSID from GatewayID");
    remove(path);
    remove(gid_path);
}

static void test_softap_param_applies_now_when_softap_not_started(void)
{
    const char *path = "wifi_desired_ch_now.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_channel = true;
    p.channel = 6;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_softap_down(), &st, &view, &verdict) == ESP_OK,
           "commit channel while Soft-AP down");
    expect(st.channel == 6, "channel written");
    expect(view.channel == 6, "view channel matches file");
    expect(verdict.kind == WIFI_PLAN_SOFTAP_DEFER, "kind still Soft-AP change");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW,
           "Soft-AP not started applies immediately");
    remove(path);
}

static void test_needs_execute_fails_when_stack_not_up(void)
{
    const char *path = "wifi_desired_no_stack.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_enabled = true;
    p.sta.enabled = true;

    wifi_desired_scene_t scene = scene_started();
    scene.stack_up = false;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_FAIL,
           "commit fails when stack is down");
    expect(verdict.action == WIFI_VERDICT_FAIL, "verdict is FAIL");
    expect(view.sta.enabled == false, "FAIL does not persist STA 启用");

    wifi_desired_view_t got;
    expect(wifi_desired_get(&got) == ESP_OK, "GET after failed execute");
    expect(got.sta.enabled == false, "GET stays at previous STA 启用");
    remove(path);
}

static void test_radio_off_applies_now_when_softap_not_started(void)
{
    const char *path = "wifi_desired_rf_off_now.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = false;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_softap_down(), &st, &view, &verdict) == ESP_OK,
           "commit radio off while Soft-AP down");
    expect(st.rf_enabled == false, "radio off persisted");
    expect(verdict.kind == WIFI_PLAN_RF_OFF_DEFER, "kind still RF_OFF");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW,
           "Soft-AP not started turns radio off now");
    remove(path);
}

static void test_identity_while_defer_pending_is_idle(void)
{
    const char *path = "wifi_desired_idle_pending.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_OK,
           "identity while defer pending");
    expect(verdict.action == WIFI_VERDICT_IDLE, "identity stays IDLE");
    expect(verdict.defer_fate == WIFI_DEFER_UNCHANGED, "identity does not touch pending");
    expect(st.channel == 1, "stored channel unchanged");
    remove(path);
}

static void test_radio_on_while_defer_pending_applies_now(void)
{
    const char *path = "wifi_desired_on_pending.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": false,\n"
               "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 1, \"max_connections\": 4},\n"
               "  \"wifi_sta\": {\"enabled\": false, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = true;

    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;
    scene.softap_started = false;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_OK,
           "radio on while defer pending");
    expect(st.rf_enabled == true, "radio on persisted");
    expect(verdict.kind == WIFI_PLAN_RF_ON_NOW, "kind RF_ON_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW,
           "radio on invalidates pending defer");
    expect(verdict.defer_fate == WIFI_DEFER_CANCEL, "radio on cancels pending defer");
    remove(path);
}

static void test_softap_change_while_defer_pending_replaces(void)
{
    const char *path = "wifi_desired_replace_defer.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_channel = true;
    p.channel = 11;

    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_OK,
           "replace pending Soft-AP change");
    expect(st.channel == 11, "new channel persisted");
    expect(view.channel == 11, "view matches new channel");
    expect(verdict.kind == WIFI_PLAN_SOFTAP_DEFER, "kind Soft-AP change");
    expect(verdict.action == WIFI_VERDICT_APPLY_DEFER,
           "pending defer is replaced not dropped");
    expect(verdict.defer_fate == WIFI_DEFER_REPLACE, "Soft-AP change replaces pending");
    remove(path);
}

static void test_defer_pending_needs_execute_fails_if_stack_down(void)
{
    const char *path = "wifi_desired_pending_no_stack.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_channel = true;
    p.channel = 8;

    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;
    scene.stack_up = false;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_FAIL,
           "cannot schedule while stack down");
    expect(verdict.action == WIFI_VERDICT_FAIL, "verdict FAIL when 排不上");
    expect(view.channel == 1, "FAIL does not persist channel");

    wifi_desired_view_t got;
    expect(wifi_desired_get(&got) == ESP_OK, "GET after failed schedule");
    expect(got.channel == 1, "GET stays at previous channel");
    remove(path);
}

static void test_out_of_range_channel_get_matches_file(void)
{
    const char *path = "wifi_desired_wide_ch.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_channel = true;
    p.channel = 14;
    p.has_max_connections = true;
    p.max_connections = 20;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene_started(), &st, &view, &verdict) == ESP_OK,
           "commit out-of-range Soft-AP numbers");
    expect(st.channel == 14, "state keeps channel 14");
    expect(st.max_connections == 20, "state keeps max_connections 20");
    expect(view.channel == 14, "commit view channel 14");
    expect(view.max_connections == 20, "commit view max_connections 20");

    wifi_desired_view_t got;
    expect(wifi_desired_get(&got) == ESP_OK, "GET after wide numbers");
    expect(got.channel == 14, "GET channel matches file");
    expect(got.max_connections == 20, "GET max_connections matches file");

    JSON_Value *root = json_parse_file(path);
    expect(root != NULL, "wide-number file readable");
    if (root) {
        JSON_Object *ap = json_object_get_object(json_value_get_object(root), "wifi_ap");
        expect(ap && json_object_get_number(ap, "channel") == 14, "file channel 14");
        expect(ap && json_object_get_number(ap, "max_connections") == 20,
               "file max_connections 20");
        json_value_free(root);
    }
    remove(path);
}

static void test_sta_enable_while_defer_pending_refreshes(void)
{
    const char *path = "wifi_desired_sta_refresh.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": true,\n"
               "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 11, \"max_connections\": 4},\n"
               "  \"wifi_sta\": {\"enabled\": false, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_enabled = true;
    p.sta.enabled = true;

    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_OK,
           "commit STA enable while defer pending");
    expect(st.sta_enabled == true, "STA 启用 written");
    expect(st.channel == 11, "Soft-AP channel kept from pending persist");
    expect(strcmp(st.sta_ssid, "Office") == 0, "STA ssid kept");
    expect(verdict.kind == WIFI_PLAN_STA_NOW, "kind STA_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "STA is APPLY_NOW");
    expect(verdict.defer_fate == WIFI_DEFER_REFRESH, "pending Soft-AP work is refreshed");

    wifi_desired_view_t got;
    expect(wifi_desired_get(&got) == ESP_OK, "GET after STA refresh");
    expect(got.sta.enabled == true, "GET STA enabled");
    expect(got.channel == 11, "GET keeps pending Soft-AP channel");

    JSON_Value *root = json_parse_file(path);
    expect(root != NULL, "refresh file readable");
    if (root) {
        JSON_Object *obj = json_value_get_object(root);
        JSON_Object *sta = obj ? json_object_get_object(obj, "wifi_sta") : NULL;
        JSON_Object *ap = obj ? json_object_get_object(obj, "wifi_ap") : NULL;
        expect(sta && json_object_get_boolean(sta, "enabled") == 1, "file STA enabled");
        expect(ap && json_object_get_number(ap, "channel") == 11, "file channel 11");
        json_value_free(root);
    }
    remove(path);
}

static void test_sta_creds_while_defer_pending_refreshes(void)
{
    const char *path = "wifi_desired_sta_creds_refresh.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": true,\n"
               "  \"wifi_ap\": {\"password\": \"ap-secret\", \"channel\": 11, \"max_connections\": 4},\n"
               "  \"wifi_sta\": {\"enabled\": true, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_ssid = true;
    strncpy(p.sta.ssid, "Plant", sizeof(p.sta.ssid) - 1);
    p.sta.has_password = true;
    strncpy(p.sta.password, "plant-pw", sizeof(p.sta.password) - 1);

    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_OK,
           "commit STA creds while defer pending");
    expect(st.sta_enabled == true, "STA 启用 unchanged");
    expect(strcmp(st.sta_ssid, "Plant") == 0, "STA ssid updated");
    expect(strcmp(st.sta_password, "plant-pw") == 0, "STA password updated");
    expect(st.channel == 11, "Soft-AP channel kept");
    expect(verdict.kind == WIFI_PLAN_STA_NOW, "kind STA_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "STA creds APPLY_NOW");
    expect(verdict.defer_fate == WIFI_DEFER_REFRESH, "creds refresh pending Soft-AP");
    expect(view.sta.enabled == true, "view STA still enabled");
    expect(view.channel == 11, "view keeps Soft-AP channel");
    remove(path);
}

static void test_sta_disable_while_defer_pending_refreshes(void)
{
    const char *path = "wifi_desired_sta_off_refresh.json";
    write_file(path,
               "{\n"
               "  \"wifi_enabled\": true,\n"
               "  \"wifi_ap\": {\"password\": \"new-ap\", \"channel\": 6, \"max_connections\": 8},\n"
               "  \"wifi_sta\": {\"enabled\": true, \"ssid\": \"Office\", \"password\": \"office-pw\"}\n"
               "}\n");
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_sta = true;
    p.sta.has_enabled = true;
    p.sta.enabled = false;

    wifi_desired_scene_t scene = scene_started();
    scene.defer_pending = true;

    wifi_desired_state_t st;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    expect(commit_at(&p, scene, &st, &view, &verdict) == ESP_OK,
           "commit STA disable while defer pending");
    expect(st.sta_enabled == false, "STA 启用 off");
    expect(strcmp(st.sta_ssid, "Office") == 0, "STA ssid kept");
    expect(strcmp(st.sta_password, "office-pw") == 0, "STA password kept");
    expect(st.channel == 6, "Soft-AP channel kept");
    expect(strcmp(st.password, "new-ap") == 0, "Soft-AP password kept");
    expect(verdict.kind == WIFI_PLAN_STA_NOW, "kind STA_NOW");
    expect(verdict.action == WIFI_VERDICT_APPLY_NOW, "disable STA APPLY_NOW");
    expect(verdict.defer_fate == WIFI_DEFER_REFRESH, "disable STA refreshes pending");

    wifi_desired_view_t got;
    expect(wifi_desired_get(&got) == ESP_OK, "GET after disable refresh");
    expect(got.sta.enabled == false, "GET STA disabled");
    expect(strcmp(got.sta.ssid, "Office") == 0, "GET STA ssid kept");
    expect(got.sta.password_set == true, "GET STA password_set");
    expect(got.channel == 6, "GET Soft-AP channel");
    expect(got.max_connections == 8, "GET Soft-AP max_connections");
    remove(path);
}

int main(void)
{
    test_missing_file_empty_patch_uses_defaults();
    test_enable_sta_with_stored_ssid_is_sta_now();
    test_empty_password_keeps_stored();
    test_omit_sta_enabled_keeps_enabled();
    test_no_sta_object_leaves_sta_and_verdict();
    test_empty_sta_object_does_not_change_creds();
    test_radio_off_and_on_verdicts();
    test_replace_store_can_clear_sta_patch_cannot();
    test_empty_sta_when_already_enabled_is_unchanged();
    test_explicit_enable_already_on_is_sta_now();
    test_disable_sta_keeps_creds_and_is_sta_now();
    test_view_softap_ssid_from_gateway_id();
    test_softap_param_applies_now_when_softap_not_started();
    test_needs_execute_fails_when_stack_not_up();
    test_radio_off_applies_now_when_softap_not_started();
    test_identity_while_defer_pending_is_idle();
    test_radio_on_while_defer_pending_applies_now();
    test_softap_change_while_defer_pending_replaces();
    test_defer_pending_needs_execute_fails_if_stack_down();
    test_out_of_range_channel_get_matches_file();
    test_sta_enable_while_defer_pending_refreshes();
    test_sta_creds_while_defer_pending_refreshes();
    test_sta_disable_while_defer_pending_refreshes();
    if (g_fails) {
        fprintf(stderr, "%d failure(s)\n", g_fails);
        return 1;
    }
    puts("ok");
    return 0;
}
