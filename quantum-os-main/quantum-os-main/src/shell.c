/* ============================================================================
 * shell.c
 * QuantumOS command shell and Command-line interface.
 * ========================================================================== */
#include "kernel.h"

static void *h_ptr[16];
static u32 h_sz[16];
#define SHELL_UNDO_DEPTH 16
enum undo_kind { UNDO_NONE, UNDO_FILESYSTEM, UNDO_USER, UNDO_TRACE, UNDO_ALLOC, UNDO_FREE, UNDO_UNSUPPORTED };
struct undo_entry { enum undo_kind kind; int value; void *ptr; u32 size; };
static struct undo_entry undo_history[SHELL_UNDO_DEPTH];
static int undo_history_count;
static struct undo_entry *active_undo;

static struct undo_entry *push_undo_entry(void) {
    if (undo_history_count == SHELL_UNDO_DEPTH) {
        if (undo_history[0].kind == UNDO_FILESYSTEM) fs_discard_oldest_undo();
        if (undo_history[0].kind == UNDO_FREE && undo_history[0].ptr)
            kfree(undo_history[0].ptr);
        memmove(&undo_history[0], &undo_history[1],
                sizeof(undo_history[0]) * (SHELL_UNDO_DEPTH - 1));
        undo_history_count--;
    }
    struct undo_entry *entry = &undo_history[undo_history_count++];
    memset(entry, 0, sizeof(*entry));
    return entry;
}

/* ---------- visual helpers ---------- */

static void ui_rule(void) {
    console_color(8);
    kputs("-------------------------------------------------------------------------------\n");
    console_color(15);
}

static void ui_header(const char *name, const char *subtitle) {
    console_color(11);
    kputs("\n  ");
    kputs(name);
    kputs("\n");
    console_color(7);
    kputs("  ");
    kputs(subtitle);
    kputs("\n");
    ui_rule();
}

static void ui_row(const char *key, const char *value) {
    int len = (int)strlen(key);
    console_color(14);
    kprintf("  %s", key);
    for (int i = len; i < 20; i++) kputc(' ');
    console_color(15);
    kputs(value);
    kputc('\n');
}

static void ui_ok(const char *text) {
    console_color(10);
    kputs("  [ OK ] ");
    console_color(15);
    kputs(text);
    kputc('\n');
}

static void ui_info(const char *text) {
    console_color(7);
    kputs("  [ .. ] ");
    console_color(15);
    kputs(text);
    kputc('\n');
}

static void ui_error(const char *text) {
    console_color(12);
    kputs("  [ERR ] ");
    console_color(15);
    kputs(text);
    kputc('\n');
}

static void ui_usage(const char *text) {
    console_color(14);
    kputs("  usage: ");
    console_color(15);
    kputs(text);
    kputc('\n');
}

static void undo_one_command(void) {
    if (!undo_history_count) {
        ui_info("Nothing to undo.");
        return;
    }
    struct undo_entry entry = undo_history[--undo_history_count];
    int undo_error = 0;
    if (entry.kind == UNDO_FILESYSTEM) undo_error = fs_undo_last();
    else if (entry.kind == UNDO_USER) cur_uid = entry.value;
    else if (entry.kind == UNDO_TRACE) trace_on = entry.value;
    else if (entry.kind == UNDO_ALLOC) {
        int id = entry.value;
        if (id >= 0 && id < 16 && h_ptr[id]) {
            kfree(h_ptr[id]); h_ptr[id] = 0; h_sz[id] = 0;
        }
    } else if (entry.kind == UNDO_FREE) {
        int id = entry.value;
        if (id >= 0 && id < 16 && !h_ptr[id]) {
            h_ptr[id] = entry.ptr; h_sz[id] = entry.size;
        }
    } else if (entry.kind == UNDO_UNSUPPORTED) undo_error = E_PERM;
    console_restore_undo_state();
    if (undo_error < 0)
        ui_error("Screen restored, but the command effect could not be undone.");
}

/* Logo wordmark: blok solid (CP437 0xDB) dengan gradasi navy -> biru -> hitam.
 * Warna 1-6 dan 9 diprogram khusus di console.c (palette_init). */
static void draw_quantumos(void) {
    static const char font[8][7][8] = {
        { ".#####.", "##...##", "##...##", "##...##", "##.#.##", "##..###", ".######" }, /* Q */
        { "##...##", "##...##", "##...##", "##...##", "##...##", "##...##", ".#####." }, /* U */
        { "..###..", ".##.##.", "##...##", "##...##", "#######", "##...##", "##...##" }, /* A */
        { "##...##", "###..##", "####.##", "##.####", "##..###", "##...##", "##...##" }, /* N */
        { "#######", "...#...", "...#...", "...#...", "...#...", "...#...", "...#..." }, /* T */
        { "##...##", "###.###", "#######", "##.#.##", "##...##", "##...##", "##...##" }, /* M */
        { ".#####.", "##...##", "##...##", "##...##", "##...##", "##...##", ".#####." }, /* O */
        { ".######", "##.....", "##.....", ".#####.", ".....##", ".....##", "######." }, /* S */
    };
    static const u8 letters[9] = { 0, 1, 2, 3, 4, 1, 5, 6, 7 };
    static const u8 grad[7] = { 1, 2, 3, 4, 5, 6, 9 };
    for (int row = 0; row < 7; row++) {
        console_color(grad[row]);
        kputs("   ");
        for (int letter = 0; letter < 9; letter++) {
            for (int col = 0; col < 7; col++)
                kputc(font[letters[letter]][row][col] == '#' ? (char)0xDB : ' ');
            if (letter < 8) kputc(' ');
            if (letter == 6) { kputc(' '); kputc(' '); kputc(' '); }  /* jarak QUANTUM | OS */
        }
        kputc('\n');
    }
}

void banner(void) {
    kputs("\n");
    draw_quantumos();
    console_color(7);
    kputs("  Operating System  v1.0  |  32-bit educational system\n");
    console_color(8);
    kputs("  --------------------------------------------------------------\n");
    console_color(10);
    kputs("  CPU  OK   TIMER  OK   MEMORY  OK   THREADS  OK   RAMFS  OK\n");
    console_color(11);
    kputs("\n  MAIN MENU\n");
    console_color(14);
    kputs("  1  Convert numbers       2  System information\n");
    kputs("  3  Processes & CPU       4  Memory management\n");
    kputs("  5  Files                 6  Users & permissions\n");
    kputs("  7  Demonstrations\n");
    console_color(7);
    kputs("\n  Type 1-7, 'help', 'demo' for the grading tour, or any command.\n");
    console_color(8);
    kputs("  --------------------------------------------------------------\n");
    console_color(15);
    console_set_header_end();
}

static const char *help_name(const char *choice) {
    if (!choice) return 0;
    if (!strcmp(choice, "1")) return "calculator";
    if (!strcmp(choice, "2")) return "system";
    if (!strcmp(choice, "3")) return "process";
    if (!strcmp(choice, "4")) return "memory";
    if (!strcmp(choice, "5")) return "filesystem";
    if (!strcmp(choice, "6")) return "security";
    if (!strcmp(choice, "7")) return "demo";
    return choice;
}

static void show_help_category(const char *choice) {
    const char *t = help_name(choice);
    if (!choice) {
        console_clear_page();
        ui_header("HELP / COMMAND MENU", "Enter 1-7 for details, or run a command");
        ui_row("1", "number conversion");
        ui_row("2", "system information");
        ui_row("3", "processes and CPU scheduling");
        ui_row("4", "memory management");
        ui_row("5", "file storage");
        ui_row("6", "users and permissions");
        ui_row("7", "operating-system demonstrations");
        ui_rule();
        ui_info("Type 1-7 to open a category, or enter a command directly.");
        ui_info("Examples: convert | ps | meminfo | ls");
        ui_info("Type 'back' to undo one of the last 16 commands.");
        return;
    }
    console_clear_page();
    if (t && !strcmp(t, "calculator")) {
        ui_header("01  NUMBER CONVERTER", "Change a value from one number base to another");
        ui_row("convert", "start the guided converter");
        ui_usage("convert 2A hex dec");
        ui_info("Bases: bin = 2, oct = 8, dec = 10, hex = 16");
        ui_info("Example: 2A in hex is 42 in decimal.");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (t && !strcmp(t, "system")) {
        ui_header("02  SYSTEM", "Basic system commands");
        ui_row("about", "show OS and hardware configuration");
        ui_row("uptime", "show time since boot");
        ui_row("clear", "clear the screen");
        ui_row("echo <text>", "print text");
        ui_row("reboot / halt", "restart / stop the virtual machine");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (t && !strcmp(t, "process")) {
        ui_header("03  PROCESSES & CPU", "View and control kernel threads");
        ui_row("ps", "list threads and their states");
        ui_row("threads", "run a thread scheduling example");
        ui_row("sched", "show CPU scheduling settings");
        ui_row("trace on|off", "show or hide thread trace messages");
        ui_row("kill <id>", "stop a thread using its ID");
        ui_info("A thread is a unit of work scheduled by the CPU.");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (t && !strcmp(t, "memory")) {
        ui_header("04  MEMORY", "Manage temporary kernel memory");
        ui_row("meminfo", "show heap capacity and usage");
        ui_row("alloc <bytes>", "reserve memory; returns a handle");
        ui_row("free <handle>", "release memory using its handle");
        ui_row("memtest", "run the memory stress test");
        ui_info("Example: alloc 128, then free 0 (if handle 0 was returned).");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (t && !strcmp(t, "filesystem")) {
        ui_header("05  FILES", "Create, read, update and delete RAM files");
        ui_row("ls", "list stored files");
        ui_row("touch <name>", "create an empty file");
        ui_row("write <name> <text>", "replace file contents");
        ui_row("append <name> <text>", "add text at the end");
        ui_row("cat <name>", "display file contents");
        ui_row("rm <name>", "delete a file");
        ui_info("Files are stored in RAM and reset when the OS restarts.");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (t && !strcmp(t, "security")) {
        ui_header("06  USERS & PERMISSIONS", "Basic account and file access controls");
        ui_row("whoami", "show the current account");
        ui_row("su guest", "switch to the guest account");
        ui_row("su root <password>", "switch to the root account");
        ui_row("chmod <OW> <file>", "set owner and other access levels");
        ui_info("Permission digits: 4 read, 2 write, 1 execute; add them together.");
        ui_info("Example: 6 means read + write. This is a teaching model.");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (t && !strcmp(t, "demo")) {
        ui_header("07  DEMONSTRATIONS", "See operating-system concepts in action");
        ui_row("demo all", "run the full 8-point grading tour");
        ui_row("race", "compare unsafe and protected shared data");
        ui_row("semaphore", "producer-consumer with counting semaphores");
        ui_row("deadlock", "create and detect a circular wait");
        ui_row("deadlock fix", "show a deadlock prevention strategy");
        console_color(8);
        kputs("  Type 'help' to show the category menu.\n");
        console_color(15);
        return;
    }
    if (choice) {
        ui_error("Unknown section. Enter a number from 1 to 7.");
        return;
    }
    ui_header("HELP / COMMAND MENU", "Enter 1-7 for details, or run a command");
    ui_row("1", "number conversion");
    ui_row("2", "system information");
    ui_row("3", "processes and CPU scheduling");
    ui_row("4", "memory management");
    ui_row("5", "file storage");
    ui_row("6", "users and permissions");
    ui_row("7", "operating-system demonstrations");
    ui_rule();
    ui_info("Type 1-7 to open a category, or enter a command directly.");
    ui_info("Examples: convert | ps | meminfo | ls");
    ui_info("Type 'back' to undo one of the last 16 commands.");
    ui_info("Scroll with the mouse wheel or PageUp / PageDown.");
}

static void open_page(const char *page) {
    show_help_category(page && !strcmp(page, "root") ? 0 : page);
}

/* Commands run directly from the main menu start on a fresh full-screen page,
   just like the 'demo' tour, instead of printing in the small area below the
   fixed boot banner. */
static const char *command_category(const char *c) {
    if (!strcmp(c, "convert")) return "1";
    if (!strcmp(c, "about") || !strcmp(c, "uptime") ||
        !strcmp(c, "reboot") || !strcmp(c, "halt")) return "2";
    if (!strcmp(c, "ps") || !strcmp(c, "threads") ||
        !strcmp(c, "sched") || !strcmp(c, "trace") ||
        !strcmp(c, "kill")) return "3";
    if (!strcmp(c, "meminfo") || !strcmp(c, "alloc") ||
        !strcmp(c, "free") || !strcmp(c, "memtest")) return "4";
    if (!strcmp(c, "ls") || !strcmp(c, "touch") ||
        !strcmp(c, "write") || !strcmp(c, "append") ||
        !strcmp(c, "cat") || !strcmp(c, "rm")) return "5";
    if (!strcmp(c, "whoami") || !strcmp(c, "su") ||
        !strcmp(c, "chmod")) return "6";
    if (!strcmp(c, "race") || !strcmp(c, "deadlock") ||
        !strcmp(c, "semaphore") || !strcmp(c, "demo")) return "7";
    return 0;
}

static int split(char *line, char **argv, int max) {
    int n = 0;
    while (*line && n < max) {
        while (*line == ' ') *line++ = 0;
        if (!*line) break;
        argv[n++] = line;
        while (*line && *line != ' ') line++;
    }
    return n;
}

static const char *rest(const char *line_orig, int skip) {      /* ambil sisa baris setelah 'skip' kata */
    const char *p = line_orig;
    for (int i = 0; i < skip; i++) { while (*p == ' ') p++; while (*p && *p != ' ') p++; }
    while (*p == ' ') p++;
    return p;
}

static int parse_u32_arg(const char *s, u32 *value) {
    u32 n = 0;
    if (!s || !*s) return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        u32 d = (u32)(*s - '0');
        if (n > (0xFFFFFFFFU - d) / 10U) return 0;
        n = n * 10U + d;
    }
    *value = n;
    return 1;
}

static void reboot(void) { outb(0x64, 0xFE); for (;;) __asm__ volatile("hlt"); }

static void report(int r) { if (r < 0) kprintf("Error: %s\n", fs_err(r)); }

static int digit_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int number_base(const char *s) {
    if (!strcmp(s, "bin") || !strcmp(s, "binary") || !strcmp(s, "biner") || !strcmp(s, "2")) return 2;
    if (!strcmp(s, "oct") || !strcmp(s, "octal") || !strcmp(s, "oktal") || !strcmp(s, "8")) return 8;
    if (!strcmp(s, "dec") || !strcmp(s, "decimal") || !strcmp(s, "desimal") || !strcmp(s, "10")) return 10;
    if (!strcmp(s, "hex") || !strcmp(s, "hexadecimal") || !strcmp(s, "heksadesimal") || !strcmp(s, "16")) return 16;
    return 0;
}

static int parse_number(const char *s, int requested_base, u32 *value, int *negative) {
    int sign = 0;
    if (*s == '-' || *s == '+') { sign = (*s == '-'); s++; }
    if (!*s) return 0;

    int prefix_base = 0;
    if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) prefix_base = 2;
    else if (s[0] == '0' && (s[1] == 'o' || s[1] == 'O')) prefix_base = 8;
    else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) prefix_base = 16;
    if (prefix_base) {
        if (requested_base && requested_base != prefix_base) return 0;
        requested_base = prefix_base;
        s += 2;
    }
    int base = requested_base ? requested_base : 10;
    if (!*s) return 0;

    u32 n = 0;
    for (; *s; s++) {
        int d = digit_value(*s);
        if (d < 0 || d >= base || n > (0xFFFFFFFFU - (u32)d) / (u32)base) return 0;
        n = n * (u32)base + (u32)d;
    }
    if (sign && n > 0x80000000U) return 0;
    *value = n;
    *negative = sign;
    return 1;
}

static const char *base_label(int base) {
    switch (base) {
    case 2: return "BIN";
    case 8: return "OCT";
    case 10: return "DEC";
    default: return "HEX";
    }
}

static void format_number(u32 value, int negative, int base, char *out) {
    static const char digits[] = "0123456789ABCDEF";
    char reverse[32];
    int n = 0, pos = 0;
    do { reverse[n++] = digits[value % (u32)base]; value /= (u32)base; } while (value);
    if (negative) out[pos++] = '-';
    while (n) out[pos++] = reverse[--n];
    out[pos] = 0;
}

static void show_all_bases(u32 value, int negative) {
    char bin[35], oct[35], dec[35], hex[35];
    format_number(value, negative, 2, bin);
    format_number(value, negative, 8, oct);
    format_number(value, negative, 10, dec);
    format_number(value, negative, 16, hex);
    kprintf("  Binary       (base 2)  : %s\n", bin);
    kprintf("  Octal        (base 8)  : %s\n", oct);
    kprintf("  Decimal      (base 10) : %s\n", dec);
    kprintf("  Hexadecimal  (base 16) : %s\n", hex);
}

static int ask_base(void) {
    char choice[8];
    u32 selected;

    for (;;) {
        console_color(11);
        kputs("\n  STEP 2 - WHAT KIND OF NUMBER DID YOU ENTER?\n");
        console_color(7);
        kputs("  Choose the format of your ORIGINAL number.\n");
        console_color(14);
        kputs("  1  Decimal      everyday numbers: 0 to 9\n");
        kputs("  2  Binary       only 0 and 1       Example: 1010\n");
        kputs("  3  Octal        digits 0 to 7      Example: 17\n");
        kputs("  4  Hexadecimal  0 to 9 and A to F  Example: 2A\n");
        console_color(7);
        kputs("  Your choice (1-4, 0 to cancel, 'back' for STEP 1): ");
        console_color(15);
        readline(choice, sizeof(choice));

        if (!strcmp(choice, "back")) return -2;
        if (parse_u32_arg(choice, &selected) && selected == 0) return -1;
        if (parse_u32_arg(choice, &selected) && selected >= 1 && selected <= 4) {
            if (selected == 1) return 10;
            if (selected == 2) return 2;
            if (selected == 3) return 8;
            return 16;
        }
        ui_error("Choose 1, 2, 3, 4, or 0 to cancel.");
    }
}

static void show_convert_input(void) {
    ui_header("NUMBER CONVERTER", "One input, four equivalent representations");
    console_color(7);
    kputs("  The base tells the OS how to read the digits you type.\n");
    kputs("  The same value can be written in four different ways.\n");
    console_color(11);
    kputs("\n  STEP 1 - ENTER YOUR NUMBER\n");
    console_color(7);
    kputs("  Type the number exactly as you see it.\n");
    console_color(14);
    kputs("  42 = decimal   101010 = binary\n");
    kputs("  52 = octal     2A = hexadecimal\n");
    console_color(11);
    kputs("  Number (or 'back' to leave): ");
    console_color(15);
}

/* Returns 1 when the user asks to undo the convert command from STEP 1. */
static int convert_number(int ac, char **av) {
    char number[64];
    int source = 0, target = 0;
    const char *input;

    if (ac == 1) {
        for (;;) {
            show_convert_input();
            readline(number, sizeof(number));
            if (!strcmp(number, "back")) return 1;
            if (!number[0]) { ui_info("Conversion cancelled."); return 0; }

            source = ask_base();
            if (source == -2) continue;
            if (source <= 0) { ui_info("Conversion cancelled."); return 0; }
            input = number;

            u32 interactive_value;
            int interactive_negative;
            if (!parse_number(input, source, &interactive_value, &interactive_negative)) {
                ui_error("This value does not match the selected number format.");
                ui_info("Enter the number again, or type 'back' at STEP 2 to return here.");
                continue;
            }
            break;
        }
    } else if (ac >= 2 && ac <= 4) {
        input = av[1];
        if (ac >= 3) source = number_base(av[2]);
        if (ac == 4) target = number_base(av[3]);
        if ((ac >= 3 && !source) || (ac == 4 && !target)) {
            ui_error("Unknown base. Use bin, oct, dec or hex.");
            ui_usage("convert 2A hex dec");
            return 0;
        }
    } else {
        ui_usage("convert [number [source [target]]]");
        return 0;
    }

    u32 value;
    int negative;
    if (!parse_number(input, source, &value, &negative)) {
        ui_error("This value does not match the selected number format.");
        ui_info("Binary: only 0-1. Octal: 0-7. Decimal: 0-9. Hexadecimal: 0-9 and A-F.");
        return 0;
    }

    console_color(11);
    kputs("\n  CONVERSION RESULT - SAME VALUE, DIFFERENT FORMATS\n");
    console_color(8);
    kputs("  --------------------------------------------------------------\n");
    console_color(7);
    kprintf("  Original input : %s (%s)\n", input, base_label(source ? source : 10));
    kputs("  Equivalent representations:\n");
    console_color(15);
    if (target) {
        char result[35];
        format_number(value, negative, target, result);
        kprintf("  %s (%s)\n", result, base_label(target));
    } else {
        show_all_bases(value, negative);
    }
    console_color(8);
    kputs("  --------------------------------------------------------------\n");
    console_color(7);
    kputs("  Tip: run 'convert' to try another number.\n");
    console_color(15);
    return 0;
}

void shell_run(void) {
    char line[128], orig[128];
    char *av[8];

    for (;;) {
        /* ================================================================
           PROMPT
           ================================================================ */
        console_color(cur_uid == UID_ROOT ? 12 : 10);
        kprintf("%s@quantumos:~%c ", uid_name(cur_uid),
                cur_uid == UID_ROOT ? '#' : '$');
        console_color(15);

        readline(line, sizeof(line));
        strncpy(orig, line, sizeof(orig) - 1);
        orig[sizeof(orig) - 1] = 0;

        int ac = split(line, av, 8);
        if (!ac) continue;
        int is_back = ac == 1 && !strcmp(av[0], "back");
        active_undo = is_back ? 0 : push_undo_entry();
        if (!is_back) console_save_undo_state();

        /* Numbered menu shortcuts: typing 1-7 opens the matching help page. */
        if (ac == 1 && av[0][1] == 0 && av[0][0] >= '1' && av[0][0] <= '7') {
            open_page(av[0]);
            continue;
        }

        const char *c = av[0];

        const char *category = command_category(c);
        if (category) show_help_category(category);

        /* ================================================================
           01. CALCULATOR
           ================================================================ */
        if (!strcmp(c, "convert")) {
            if (convert_number(ac, av)) {
                undo_one_command();
                continue;
            }

        /* ================================================================
           02. SYSTEM
           ================================================================ */
        } else if (!strcmp(c, "help") || !strcmp(c, "menu") || !strcmp(c, "?")) {
            open_page(ac > 1 ? av[1] : "root");

        } else if (!strcmp(c, "back")) {
            undo_one_command();

        } else if (!strcmp(c, "about")) {
            ui_header("SYSTEM INFORMATION", "QuantumOS kernel profile");
            ui_row("OS", "QuantumOS v1.0");
            ui_row("Type", "Educational 32-bit operating system");
            ui_row("Interface", "Command-line shell");
            ui_row("CPU", "i386 protected mode");
            ui_row("Scheduler", "Preemptive Round Robin");
            ui_row("Quantum", "3 ticks / 30 ms");
            ui_row("Timer", "PIT 100 Hz");
            ui_row("Heap", "512 KB first-fit allocator");
            ui_row("Filesystem", "RAMFS");
            ui_row("Access", "root / guest");
            ui_ok("Kernel initialization completed.");

        } else if (!strcmp(c, "clear")) {
            console_clear();

        } else if (!strcmp(c, "echo")) {
            kprintf("%s\n", rest(orig, 1));

        } else if (!strcmp(c, "uptime")) {
            kprintf("Uptime: %u.%02u seconds (%u ticks)\n",
                    ticks / TICK_HZ, ticks % TICK_HZ, ticks);

        } else if (!strcmp(c, "reboot")) {
            reboot();

        } else if (!strcmp(c, "halt")) {
            kprintf("System halted.\n");
            for (;;) __asm__ volatile("cli; hlt");

        /* ================================================================
           03. PROCESS / SCHEDULER
           ================================================================ */
        } else if (!strcmp(c, "ps")) {
            threads_dump();

        } else if (!strcmp(c, "threads")) {
            demo_threads();

        } else if (!strcmp(c, "sched")) {
            kprintf("Scheduler : Preemptive Round Robin\n");
            kprintf("Quantum   : %d tick (%d ms)\n",
                    QUANTUM, QUANTUM * 1000 / TICK_HZ);
            kprintf("Timer     : PIT %d Hz\n", TICK_HZ);
            kprintf("Switches  : %u\n", ctx_switches);

        } else if (!strcmp(c, "trace")) {
            if (ac > 1) {
                if (!strcmp(av[1], "on")) {
                    active_undo->value = trace_on;
                    trace_on = 1;
                    active_undo->kind = UNDO_TRACE;
                } else if (!strcmp(av[1], "off")) {
                    active_undo->value = trace_on;
                    trace_on = 0;
                    active_undo->kind = UNDO_TRACE;
                }
                else { kputs("Usage: trace on|off\n"); continue; }
            }
            kprintf("Thread trace: %s\n", trace_on ? "ON" : "OFF");

        } else if (!strcmp(c, "kill")) {
            if (ac < 2) {
                kprintf("Usage: kill <tid>\n");
            } else {
                u32 tid;
                if (!parse_u32_arg(av[1], &tid) || tid > 0x7FFFFFFFU) {
                    kputs("Invalid thread ID.\n");
                } else {
                    int result = thread_kill((int)tid);
                    if (result) kputs("Thread not found or not safe to terminate.\n");
                    else { active_undo->kind = UNDO_UNSUPPORTED; kputs("Thread terminated.\n"); }
                }
            }

        /* ================================================================
           04. MEMORY
           ================================================================ */
        } else if (!strcmp(c, "meminfo")) {
            struct meminfo m;
            mem_info(&m);
            kprintf("Heap total : %u B\n", m.total);
            kprintf("Used       : %u B\n", m.used);
            kprintf("Available  : %u B\n", m.free);
            kprintf("Blocks     : %u\n", m.nblocks);
            kprintf("Allocations: %u\n", m.nalloc);
            kprintf("Frees      : %u\n", m.nfree);
            kprintf("OOM fails  : %u\n", m.nfail);

        } else if (!strcmp(c, "alloc")) {
            if (ac < 2) {
                kprintf("Usage: alloc <byte>\n");
                continue;
            }

            u32 n;
            if (!parse_u32_arg(av[1], &n) || n == 0) {
                kputs("Invalid size. Enter a positive decimal byte count.\n");
                continue;
            }
            int id = -1;
            for (int i = 0; i < 16; i++)
                if (!h_ptr[i]) {
                    id = i;
                    break;
                }

            void *p = id >= 0 ? kmalloc(n) : 0;
            if (!p) {
                kprintf("Allocation failed: %s\n",
                        id < 0 ? "handle table full"
                               : "Out of Memory (kernel safe)");
            } else {
                h_ptr[id] = p;
                h_sz[id] = n;
                active_undo->kind = UNDO_ALLOC;
                active_undo->value = id;
                kprintf("Handle %d: %u byte @ %p\n", id, n, p);
            }

        } else if (!strcmp(c, "free")) {
            u32 parsed_id;
            int id = (ac > 1 && parse_u32_arg(av[1], &parsed_id) && parsed_id < 16)
                     ? (int)parsed_id : -1;
            if (id < 0 || !h_ptr[id]) {
                kprintf("Invalid handle.\n");
            } else {
                active_undo->ptr = h_ptr[id];
                active_undo->size = h_sz[id];
                active_undo->kind = UNDO_FREE;
                active_undo->value = id;
                h_ptr[id] = 0;
                kprintf("Handle %d released (%u byte)\n", id, h_sz[id]);
            }

        } else if (!strcmp(c, "memtest")) {
            active_undo->kind = UNDO_UNSUPPORTED;
            demo_memtest();

        /* ================================================================
           05. FILESYSTEM
           ================================================================ */
        } else if (!strcmp(c, "ls")) {
            fs_list();

        } else if (!strcmp(c, "touch")) {
            if (ac < 2)
                kprintf("Usage: touch <file>\n");
            else {
                int r = fs_create(av[1]);
                report(r);
                if (!r) active_undo->kind = UNDO_FILESYSTEM;
            }

        } else if (!strcmp(c, "write") || !strcmp(c, "append")) {
            if (ac < 3) {
                kprintf("Usage: %s <file> <text>\n", c);
                continue;
            }

            int r = fs_write(av[1], rest(orig, 2), c[0] == 'a');
            report(r);
            if (!r) { active_undo->kind = UNDO_FILESYSTEM; kprintf("OK\n"); }

        } else if (!strcmp(c, "cat")) {
            if (ac < 2) {
                kprintf("Usage: cat <file>\n");
                continue;
            }

            const char *d;
            u32 sz;
            int r = fs_read(av[1], &d, &sz);

            if (r < 0) {
                report(r);
            } else {
                kputs(d);
                if (!sz || d[sz - 1] != '\n')
                    kputc('\n');
            }

        } else if (!strcmp(c, "rm")) {
            if (ac < 2) {
                kprintf("Usage: rm <file>\n");
            } else {
                int r = fs_delete(av[1]);
                report(r);
                if (!r) { active_undo->kind = UNDO_FILESYSTEM; kprintf("OK\n"); }
            }

        /* ================================================================
           06. SECURITY
           ================================================================ */
        } else if (!strcmp(c, "whoami")) {
            kprintf("%s (uid %d)\n", uid_name(cur_uid), cur_uid);

        } else if (!strcmp(c, "su")) {
            if (ac < 2) {
                kprintf("Usage: su <root|guest> [password]\n");
                continue;
            }

            int old_uid = cur_uid;
            int r = user_switch(av[1], ac > 2 ? av[2] : 0);
            if (r < 0)
                kprintf("su: failed (%s)\n",
                        r == E_PERM ? "wrong password" : "unknown user");
            else {
                active_undo->kind = UNDO_USER;
                active_undo->value = old_uid;
                kprintf("Current user: %s\n", uid_name(cur_uid));
            }

        } else if (!strcmp(c, "chmod")) {
            if (ac < 3 || strlen(av[1]) != 2) {
                kprintf("Usage: chmod <OW> <file>  (example: chmod 64 a.txt)\n");
                continue;
            }

            if (av[1][0] < '0' || av[1][0] > '7' ||
                av[1][1] < '0' || av[1][1] > '7') {
                kputs("Permission values must be between 0 and 7.\n");
                continue;
            }
            int r = fs_chmod(av[2], av[1][0] - '0', av[1][1] - '0');
            report(r);
            if (!r) { active_undo->kind = UNDO_FILESYSTEM; kprintf("OK\n"); }

        /* ================================================================
           07. KERNEL DEMONSTRATIONS
           ================================================================ */
        } else if (!strcmp(c, "race")) {
            active_undo->kind = UNDO_UNSUPPORTED;
            demo_race();

        } else if (!strcmp(c, "deadlock")) {
            active_undo->kind = UNDO_UNSUPPORTED;
            demo_deadlock(ac > 1 && !strcmp(av[1], "fix"));

        } else if (!strcmp(c, "semaphore")) {
            active_undo->kind = UNDO_UNSUPPORTED;
            demo_semaphore();

        } else if (!strcmp(c, "demo")) {
            active_undo->kind = UNDO_UNSUPPORTED;
            demo_all();

        /* ================================================================
           UNKNOWN COMMAND
           ================================================================ */
        } else {
            console_color(12);
            kprintf("Unknown command: '%s'\n", c);
            console_color(15);
            kputs("Type 'help' to view the numbered command menu.\n");
        }
    }
}

