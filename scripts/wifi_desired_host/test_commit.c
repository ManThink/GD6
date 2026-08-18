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

static void test_missing_file_empty_patch_uses_defaults(void)
{
    const char *path = "wifi_desired_missing.json";
    remove(path);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    wifi_desired_state_t st;
    memset(&st, 0, sizeof(st));
    wifi_apply_plan_t plan;
    memset(&plan, 0, sizeof(plan));

    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit missing file");
    expect(st.rf_enabled == true, "default radio on");
    expect(strcmp(st.password, "lgw12345678") == 0, "default Soft-AP password");
    expect(st.channel == 1, "default channel");
    expect(st.max_connections == 4, "default max_conn");
    expect(st.sta_enabled == false, "default STA off");
    expect(st.sta_ssid[0] == '\0', "default STA ssid empty");
    expect(plan.kind == WIFI_PLAN_UNCHANGED, "empty patch is UNCHANGED");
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit enable STA");
    expect(st.sta_enabled == true, "STA 启用 written");
    expect(strcmp(st.sta_ssid, "Office") == 0, "STA ssid kept");
    expect(strcmp(st.sta_password, "office-pw") == 0, "STA password kept");
    expect(plan.kind == WIFI_PLAN_STA_NOW, "plan STA_NOW");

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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit empty passwords");
    expect(strcmp(st.sta_password, "office-pw") == 0, "STA password not wiped");
    expect(strcmp(st.password, "ap-secret") == 0, "Soft-AP password not wiped");
    remove(path);
}

static void test_omit_sta_enabled_keeps_switch(void)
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit omit enabled");
    expect(st.sta_enabled == false, "STA 启用 kept false");
    expect(strcmp(st.sta_ssid, "NewNet") == 0, "ssid updated");
    remove(path);
}

static void test_no_sta_object_leaves_sta_and_plan(void)
{
    const char *path = "wifi_desired_no_sta.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_channel = true;
    p.channel = 6;

    wifi_desired_state_t st;
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit channel only");
    expect(st.sta_enabled == false, "STA untouched");
    expect(strcmp(st.sta_ssid, "Office") == 0, "STA ssid untouched");
    expect(st.channel == 6, "channel written");
    expect(plan.kind == WIFI_PLAN_SOFTAP_DEFER, "channel change defers Soft-AP");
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit empty sta");
    expect(st.sta_enabled == false, "empty sta keeps enable");
    expect(strcmp(st.sta_ssid, "Office") == 0, "empty sta keeps ssid");
    expect(plan.kind == WIFI_PLAN_UNCHANGED, "empty sta no STA plan");
    remove(path);
}

static void test_radio_off_and_on_plans(void)
{
    const char *path = "wifi_desired_radio.json";
    write_file(path, k_office);
    wifi_desired_set_store_path(path);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = false;
    wifi_desired_state_t st;
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit radio off");
    expect(st.rf_enabled == false, "radio off persisted");
    expect(plan.kind == WIFI_PLAN_RF_OFF_DEFER, "radio off defers");

    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = true;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit radio on");
    expect(st.rf_enabled == true, "radio on persisted");
    expect(plan.kind == WIFI_PLAN_RF_ON_NOW, "radio on immediate");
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "empty creds patch");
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit empty sta while on");
    expect(st.sta_enabled == true, "already-on STA stays on");
    expect(strcmp(st.sta_ssid, "Office") == 0, "already-on ssid kept");
    expect(plan.kind == WIFI_PLAN_UNCHANGED, "empty sta object is UNCHANGED");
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit re-enable");
    expect(st.sta_enabled == true, "STA stays enabled");
    expect(plan.kind == WIFI_PLAN_STA_NOW, "explicit enabled true is STA_NOW");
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
    wifi_apply_plan_t plan;
    expect(wifi_desired_commit(&p, &st, &plan) == ESP_OK, "commit disable STA");
    expect(st.sta_enabled == false, "STA 启用 cleared");
    expect(strcmp(st.sta_ssid, "Office") == 0, "disable keeps ssid");
    expect(strcmp(st.sta_password, "office-pw") == 0, "disable keeps password");
    expect(plan.kind == WIFI_PLAN_STA_NOW, "disable STA still STA_NOW");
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

int main(void)
{
    test_missing_file_empty_patch_uses_defaults();
    test_enable_sta_with_stored_ssid_is_sta_now();
    test_empty_password_keeps_stored();
    test_omit_sta_enabled_keeps_switch();
    test_no_sta_object_leaves_sta_and_plan();
    test_empty_sta_object_does_not_change_creds();
    test_radio_off_and_on_plans();
    test_replace_store_can_clear_sta_patch_cannot();
    test_empty_sta_when_already_enabled_is_unchanged();
    test_explicit_enable_already_on_is_sta_now();
    test_disable_sta_keeps_creds_and_is_sta_now();
    test_view_softap_ssid_from_gateway_id();
    if (g_fails) {
        fprintf(stderr, "%d failure(s)\n", g_fails);
        return 1;
    }
    puts("ok");
    return 0;
}
