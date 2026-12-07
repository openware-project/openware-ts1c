/*
 * The station's screens on the computer (make screens): the firmware's own drawing -- ui_station.c, home_station.c,
 * oled.c, fonts.c -- built for the host and fed with frames on stdin; the framebuffer of the last frame (oled_fb,
 * 1024 bytes) goes to stdout. tools/screens.py writes the frames and turns the framebuffers into PNGs.
 *
 * A frame, whitespace-separated numbers:
 *   screen item edit saved capped anim linked docked iron_pd released fahrenheit
 *                                                station_settings.screen; the menu item (-1 home); whether it is
 *                                                being edited (0 the list); its saved mark; whether the ceiling hint shows (0/1);
 *                                                the chevrons' phase; the link; the station's dock sensor; 1: the PD page shows
 *                                                the iron's PD (the snapshot below), 0: the station's; the paired iron
 *                                                released (pair_station_released()); Temp Unit (1: deg F)
 *   TS1C_TEL_COUNT words                         the telemetry of the reading on show
 *   n, then n x (tip_dc power_dw reg_sp_c reg_src)  the readings before it, the oldest first, the last one the reading
 *                                                on show
 * Every frame starts from an empty history.
 *
 * With the argument logo it reads nothing and writes the start screen, logo_frame copied into oled_fb as
 * ui_station_init() does; with noiron, the home screen of a station without an iron of its own; with noiron-wait, the
 * same while an iron in the dock is being checked; with reset, that screen under the note after Reset.
 *
 * ui_station.c and settings_station.c are included, not linked: draw() and the menu's state are static there, and the
 * settings start from the firmware's defaults. What they call beyond the drawing is stubbed below. The Versions page
 * (A on Versions) reads the loader's flash and is not drawn here; its row in the list is. The PD page is drawn.
 */

#include <stdio.h>
#include <string.h>

#include "charger.h"
#include "settings_station.c"
#include "ui_station.c"

static struct station_link link;
static bool docked;
static bool paired = true;
static bool checking;
static bool released;

const struct station_link *ble_station_link(void) { return &link; }
bool ble_station_set_temperature(uint16_t c) { (void)c; return false; }
bool ble_station_send_settings(void) { return false; }
bool ble_station_send_dock(void) { return false; }
bool dock_station_iron_in(void) { return docked; }
bool pair_station_docked(void) { return docked && link.linked; }   /* as the firmware's: only an iron on the link */
bool pair_station_paired(void) { return paired; }
bool pair_station_checking(void) { return checking; }
bool pair_station_released(void) { return released; }
bool pair_station_release(bool on, const char *why) { (void)why; released = on; return true; }
/* The home screens' PD contract: none, as on the bench's USB port; the PD page's is the charger's (charger.h). */
uint32_t pd_contract_mv(void) { return 0; }
uint32_t pd_budget_ma(void) { return 0; }

void pd_status_get(struct pd_status *out)
{
    *out = charger;
}

/* The iron's PD page: the iron on a charger with a 12 V 3 A contract out of 5, 9, 12 V 3 A, 15 V 2.67 A and 20 V 2 A. */
static void iron_snapshot(void)
{
    const uint32_t pdo[] = { FIXED(5000, 3000), FIXED(9000, 3000), FIXED(12000, 3000), FIXED(15000, 2670), FIXED(20000, 2000) };

    link.pd[TS1C_PDW_STATE] = PD_ST_READY;
    link.pd[TS1C_PDW_CC] = 1;
    link.pd[TS1C_PDW_BC_LVL] = 2;
    link.pd[TS1C_PDW_REV] = 3;
    link.pd[TS1C_PDW_PDO_COUNT] = sizeof(pdo) / sizeof(pdo[0]);
    for (unsigned i = 0; i < sizeof(pdo) / sizeof(pdo[0]); i++) {
        link.pd[TS1C_PDW_PDO + i] = (int32_t)pdo[i];
    }
    link.pd[TS1C_PDW_REQ_MV] = 12000;
    link.pd[TS1C_PDW_REQ_MA] = 3000;
    link.pd[TS1C_PDW_CONTRACT_MV] = 12000;
    link.pd[TS1C_PDW_CONTRACT_MA] = 3000;
    link.pd[TS1C_PDW_LONGEST_US] = 95;
    link.pd_valid = true;
}

void buzzer_beep(unsigned count) { (void)count; }
bool pd_source_hv(void) { return true; }
bool flash_erase_page(uint32_t addr) { (void)addr; return false; }
bool flash_write(uint32_t addr, const uint8_t *data, uint16_t len) { (void)addr; (void)data; (void)len; return false; }
void log_printf(const char *fmt, ...) { (void)fmt; }
uint32_t TMOS_GetSystemClock(void) { return 0; }
void spin_ms(uint32_t ms) { (void)ms; }

static bool read_int(int *v)
{
    return scanf("%d", v) == 1;
}

/* One frame from stdin into the link, the history and the user interface's state; false at the end of the input. */
static bool read_frame(void)
{
    int screen, item, edit, saved, capped, anim_phase, linked, dk, iron, rel, fahrenheit, n, v;

    if (scanf("%d %d %d %d %d %d %d %d %d %d %d", &screen, &item, &edit, &saved, &capped, &anim_phase, &linked, &dk, &iron,
              &rel, &fahrenheit) != 11) {
        return false;
    }
    released = rel != 0;
    station_settings.fahrenheit = (uint8_t)(fahrenheit != 0);
    station_settings.screen = (uint8_t)screen;
    menu_item = item;
    menu_edit = edit != 0;
    menu_saved = saved != 0;
    menu_capped = capped != 0;
    anim = (unsigned)anim_phase;
    docked = dk != 0;
    pd_iron = iron != 0;
    link.pd_valid = false;
    if (pd_iron) {
        iron_snapshot();
    }
    for (unsigned i = 0; i < TS1C_TEL_COUNT; i++) {
        if (!read_int(&v)) {
            return false;
        }
        link.tel[i] = v;
    }
    if (!read_int(&n)) {
        return false;
    }
    struct station_link reading = link;

    home_station_clear();
    for (int k = 0; k < n; k++) {
        int t, p, sp, src;

        if (scanf("%d %d %d %d", &t, &p, &sp, &src) != 4) {
            return false;
        }
        reading.tel[TS1C_TEL_TIP_DC] = t;
        reading.tel[TS1C_TEL_POWER_DW] = p;
        reading.tel[TS1C_TEL_REG_SP_C] = sp;
        reading.tel[TS1C_TEL_REG_SRC] = src;
        home_station_sample(&reading);
    }
    link.linked = linked != 0;
    return true;
}

int main(int argc, char **argv)
{
    bool any = false;

    if (argc > 1 && strcmp(argv[1], "logo") == 0) {
        for (unsigned i = 0; i < sizeof(oled_fb); i++) {
            oled_fb[i] = logo_frame[i];
        }
        fwrite(oled_fb, 1, sizeof(oled_fb), stdout);
        return 0;
    }

    copy(&station_settings, &defaults, sizeof(station_settings));
    for (unsigned i = 0; i < TEMP_COUNT; i++) {
        temp_f[i] = c_to_f(*temp_c[i]);
    }
    if (argc > 1 && (strcmp(argv[1], "noiron") == 0 || strcmp(argv[1], "noiron-wait") == 0 || strcmp(argv[1], "reset") == 0)) {
        paired = false;
        checking = strcmp(argv[1], "noiron-wait") == 0;
        show_reset = strcmp(argv[1], "reset") == 0;
        menu_item = ITEM_HOME;
        draw(&link);
        fwrite(oled_fb, 1, sizeof(oled_fb), stdout);
        return 0;
    }
    while (read_frame()) {
        draw(&link);
        any = true;
    }
    if (!any) {
        fprintf(stderr, "no frame on stdin\n");
        return 1;
    }
    fwrite(oled_fb, 1, sizeof(oled_fb), stdout);
    return 0;
}
