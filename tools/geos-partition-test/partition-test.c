/* Read-only GEOS64/Wheels64 partition-name stress test. */
#include <geos.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/* cc65's curDirHead macro casts to an array typedef, which newer cc65
   rejects. This is the same documented GEOS64 buffer address. */
#define HEADER_BUFFER ((unsigned char *)0x8200)

unsigned char gp_device, gp_part, gp_length;
unsigned char gp_reply[64];
unsigned char gp_read(void);

static unsigned char reference[255][19];
static unsigned char header[256];
static unsigned char snapshot[256], guard[256];
static unsigned long recovered, repeated, retry_errors;
static unsigned char memory_fault;
#define EVENT_COUNT 8
struct event {
    unsigned long read;
    unsigned char offset, expected, actual;
};
static struct event events[EVENT_COUNT];
static unsigned char event_count;
static unsigned long passes, reads, errors, bad_reads, bad_bytes, low_bits;
static unsigned char first_saved, first_slot, first_offset, first_old, first_new;
static char display_name[17], line[64];
static struct window strip = {0, 0, 0, 319};

static void row(unsigned char y, const char *s)
{
    strip.top = y - 9;
    strip.bot = y + 2;
    InitDrawWindow(&strip);
    SetPattern(0);
    Rectangle();
    PutString((char *)s, y, 4);
}

static void name_text(const unsigned char *p)
{
    unsigned char i, c;
    for (i = 0; i < 16; ++i) {
        c = p[i];
        if (c == 0 || c == 0xa0) c = ' ';
        else {
            c &= 0x7f;
            if (c < 32 || c > 126) c = '?';
        }
        display_name[i] = c;
    }
    display_name[16] = 0;
}

static void compare(const unsigned char *a, const unsigned char *b,
                    unsigned count, unsigned char slot)
{
    unsigned i;
    unsigned char different = 0;
    for (i = 0; i < count; ++i) {
        if (a[i] == b[i]) continue;
        different = 1;
        ++bad_bytes;
        if ((unsigned char)(a[i] | 3) == b[i]) ++low_bits;
        if (!first_saved) {
            first_saved = 1;
            first_slot = slot;
            first_offset = (unsigned char)i;
            first_old = a[i];
            first_new = b[i];
        }
    }
    if (different) ++bad_reads;
}

static void counters(void)
{
    sprintf(line, "Passes: %lu   Reads: %lu", passes, reads);
    row(73, line);
    sprintf(line, "I/O errors: %lu   Changed reads: %lu", errors, bad_reads);
    row(89, line);
    sprintf(line, "Changed bytes: %lu   OR $03: %lu", bad_bytes, low_bits);
    row(105, line);
    if (first_saved) {
        sprintf(line, "First: part %u offset %u: $%02X > $%02X",
                first_slot, first_offset, first_old, first_new);
        row(137, line);
    }
}

/* Binary G-P responses include NULs. No string parsing or name sanitization
   happens before comparison. Empty partition entries only compare type. */
static unsigned char query(unsigned char part)
{
    unsigned char e;
    gp_part = part;
    PurgeTurbo();
    e = gp_read();
    if (e) return e;
    if (gp_reply[0] == 0) {
        memset(gp_reply + 1, 0, 18);
        return 0;
    }
    if (gp_length < 19 ||
        (gp_reply[0] > 7 && gp_reply[0] != 255)) return 4;
    return 0;
}

static void table_test(void)
{
    unsigned part;
    unsigned char e, stopped = 0;
    row(25, "Partition table: ordinary IEC (G-P)");
    row(41, "First sweep records reference names.");
    while (!stopped) {
        for (part = 0; part < 255; ++part) {
            if (kbhit()) { stopped = 1; break; }
            e = query((unsigned char)part);
            ++reads;
            if (e) {
                ++errors;
                sprintf(line, "Part %u: read failed (%u). Stopped.", part, e);
                row(121, line);
                stopped = 1;
                break;
            }
            if (!passes) memcpy(reference[part], gp_reply, 19);
            else compare(reference[part], gp_reply, 19, (unsigned char)part);
            if (gp_reply[0]) {
                name_text(gp_reply + 3);
                sprintf(line, "Part %u: %s", part, display_name);
                row(57, line);
            }
            counters();
        }
        if (part == 255) {
            ++passes;
            row(41, "Comparing against first complete sweep.");
            counters();
        }
    }
    EnterTurbo();
}

static void header_test(void)
{
    unsigned char e;
    unsigned i;
    unsigned long previous_bad;
    row(25, "Current volume: GEOS driver (GetDirHead)");
    row(41, "256 header bytes compared each read.");
    e = GetDirHead();
    if (e) {
        ++errors;
        row(121, "Cannot read volume header. Stopped.");
        counters();
        return;
    }
    memcpy(header, HEADER_BUFFER, 256);
    memcpy(guard, header, 256);
    name_text(header + OFF_DISK_NAME);
    sprintf(line, "Volume: %s", display_name);
    row(57, line);
    while (!kbhit()) {
        if (memcmp(header, guard, 256)) {
            memory_fault = 1;
            row(121, "Reference RAM changed. Stopped.");
            break;
        }
        e = GetDirHead();
        memcpy(snapshot, HEADER_BUFFER, 256);
        ++reads;
        if (e) {
            ++errors;
            sprintf(line, "GEOS read error $%02X. Stopped.", e);
            row(121, line);
            break;
        }
        previous_bad = bad_reads;
        compare(header, snapshot, 256, gp_part);
        if (bad_reads != previous_bad) {
            for (i = 0; i < 256 && event_count < EVENT_COUNT; ++i) {
                if (header[i] != snapshot[i]) {
                    events[event_count].read = reads;
                    events[event_count].offset = (unsigned char)i;
                    events[event_count].expected = header[i];
                    events[event_count].actual = snapshot[i];
                    ++event_count;
                }
            }
            e = GetDirHead(); /* Separate retry; excluded from main counts. */
            if (e) ++retry_errors;
            else if (!memcmp(header, HEADER_BUFFER, 256)) ++recovered;
            else ++repeated;
            sprintf(line, "Retry OK: %lu Bad: %lu I/O: %lu",
                    recovered, repeated, retry_errors);
            row(121, line);
        }
        ++passes;
        counters();
    }
    /* Do not leave a subsequently damaged header in the OS buffer. */
    memcpy(HEADER_BUFFER, header, 256);
    counters();
}

static void show_events(void)
{
    unsigned char i;
    clrscr();
    row(12, "H failures - first 8 changed bytes");
    row(28, "Read number / offset / expected > received");
    for (i = 0; i < event_count; ++i) {
        sprintf(line, "%lu / %u / $%02X > $%02X", events[i].read,
                events[i].offset, events[i].expected, events[i].actual);
        row(44 + i * 14, line);
    }
    sprintf(line, "Retry OK: %lu Bad: %lu I/O: %lu",
            recovered, repeated, retry_errors);
    row(163, line);
    row(179, memory_fault ? "Reference RAM CHANGED" : "Reference RAM guard: no change detected");
    row(195, "Photograph this page; RETURN exits.");
}

int main(void)
{
    unsigned char choice;
    UseSystemFont();
    if (get_ostype() & 0x80) {
        DlgBoxOk("This build is for GEOS64/Wheels64.", "Run it in C64 mode.");
        return 0;
    }
    gp_device = curDrive;
    clrscr();
    row(12, "PiCMD partition read test 1.1");
    sprintf(line, "Target: launch drive, device %u", gp_device);
    row(36, line);
    row(60, "Copy this application onto the CMD HD");
    row(76, "and launch it from the partition to test.");
    row(104, "T: repeat all partition names (ordinary IEC)");
    row(120, "H: repeat current header (GEOS driver)");
    row(152, "Q: quit. Test makes no disk writes.");
    do { choice = cgetc(); } while (choice != 't' && choice != 'T' &&
                                    choice != 'h' && choice != 'H' &&
                                    choice != 'q' && choice != 'Q');
    if (choice == 'q' || choice == 'Q') return 0;
    if (query(255) || gp_reply[0] == 0) {
        EnterTurbo();
        DlgBoxOk("Launch this from a CMD HD partition.", "No valid G-P response on this drive.");
        return 0;
    }
    gp_part = gp_reply[2];
    EnterTurbo();
    while (kbhit()) cgetc();
    clrscr();
    sprintf(line, "PiCMD read test - device %u", gp_device);
    row(12, line);
    row(181, "Any key stops; results remain on screen.");
    if (choice == 't' || choice == 'T') table_test();
    else header_test();
    while (kbhit()) cgetc();
    row(165, "STOPPED - photograph these results.");
    if (event_count || memory_fault)
        row(181, "RETURN shows failure details.");
    else
        row(181, "Press RETURN to return to the desktop.");
    while (cgetc() != 13) { }
    if (event_count || memory_fault) {
        show_events();
        while (cgetc() != 13) { }
    }
    return 0;
}
