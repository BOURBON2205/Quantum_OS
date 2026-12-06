/* ============================================================================
 * fs.c
 * RAM filesystem, CRUD operations, and root/guest access control.
 * ========================================================================== */
#include "kernel.h"

#define MAX_FILES 32
#define NAME_LEN  24
#define FS_UNDO_DEPTH 16

struct file {
    int used;
    char name[NAME_LEN];
    char *data;
    u32 size;
    u32 cap;
    int owner;
    u8 p_owner;
    u8 p_other;
};
static struct file files[MAX_FILES];
int cur_uid = UID_GUEST;                          /* QuantumOS boots as guest. */

struct fs_undo_record {
    int valid;
    int existed;
    char name[NAME_LEN];
    char *data;
    u32 size;
    int owner;
    u8 p_owner;
    u8 p_other;
};
static struct fs_undo_record fs_undo_stack[FS_UNDO_DEPTH];
static int fs_undo_count;

const char *uid_name(int uid) {
    return uid == UID_ROOT ? "root" : "guest";
}

int user_switch(const char *name, const char *pass) {
    if (!name) return E_NOENT;
    if (!strcmp(name, "guest")) {
        cur_uid = UID_GUEST;
        return 0;
    }

    if (!strcmp(name, "root")) {
        if (pass && !strcmp(pass, "toor")) {
            cur_uid = UID_ROOT;
            return 0;
        }
        return E_PERM;
    }
    return E_NOENT;
}

static struct file *find(const char *n) {
    if (!n) return 0;
    for (int i = 0; i < MAX_FILES; i++) if (files[i].used && !strcmp(files[i].name, n)) return &files[i];
    return 0;
}

static int prepare_undo(struct fs_undo_record *record, const char *name) {
    memset(record, 0, sizeof(*record));
    strncpy(record->name, name, NAME_LEN - 1);
    struct file *f = find(name);
    if (!f) return 1;
    record->existed = 1;
    record->size = f->size;
    record->owner = f->owner;
    record->p_owner = f->p_owner;
    record->p_other = f->p_other;
    if (f->size) {
        record->data = kmalloc(f->size + 1);
        if (!record->data) return 0;
        memcpy(record->data, f->data, f->size + 1);
    }
    return 1;
}

static void commit_undo(struct fs_undo_record *record) {
    if (fs_undo_count == FS_UNDO_DEPTH) fs_discard_oldest_undo();
    fs_undo_stack[fs_undo_count] = *record;
    fs_undo_stack[fs_undo_count].valid = 1;
    fs_undo_count++;
    record->data = 0;
}

static void discard_undo(struct fs_undo_record *record) {
    if (record->data) kfree(record->data);
}

int fs_undo_last(void) {
    if (!fs_undo_count) return E_NOENT;
    struct fs_undo_record record = fs_undo_stack[--fs_undo_count];
    memset(&fs_undo_stack[fs_undo_count], 0, sizeof(fs_undo_stack[fs_undo_count]));
    struct file *f = find(record.name);
    if (f) {
        if (f->data) kfree(f->data);
        memset(f, 0, sizeof(*f));
    }
    if (record.existed) {
        int slot = -1;
        for (int i = 0; i < MAX_FILES; i++) {
            if (!files[i].used) { slot = i; break; }
        }
        if (slot < 0) return E_FULL;
        f = &files[slot];
        memset(f, 0, sizeof(*f));
        f->used = 1;
        strncpy(f->name, record.name, NAME_LEN - 1);
        f->data = record.data;
        f->size = record.size;
        f->cap = record.size ? record.size + 1 : 0;
        f->owner = record.owner;
        f->p_owner = record.p_owner;
        f->p_other = record.p_other;
        record.data = 0;
    }
    if (record.data) kfree(record.data);
    return 0;
}

void fs_discard_oldest_undo(void) {
    if (!fs_undo_count) return;
    if (fs_undo_stack[0].data) kfree(fs_undo_stack[0].data);
    for (int i = 1; i < fs_undo_count; i++) fs_undo_stack[i - 1] = fs_undo_stack[i];
    memset(&fs_undo_stack[--fs_undo_count], 0, sizeof(fs_undo_stack[0]));
}

/* Root bypasses file permission checks; other users use owner/other bits. */
static int allowed(struct file *f, int want) {
    if (cur_uid == UID_ROOT) return 1;
    u8 p = (f->owner == cur_uid) ? f->p_owner : f->p_other;
    return (p & want) == want;
}

static int create_as(const char *name, int uid, int po, int pt) {
    if (!name || !*name || strlen(name) >= NAME_LEN) return E_NOENT;
    for (const char *c = name; *c; c++)
        if ((u8)*c < 33 || *c == '/' || *c == '\\' || *c == ':') return E_NOENT;
    if (find(name)) return E_EXIST;
    for (int i = 0; i < MAX_FILES; i++) if (!files[i].used) {
        struct file *f = &files[i];
        memset(f, 0, sizeof(*f));
        f->used = 1; strncpy(f->name, name, NAME_LEN - 1);
        f->owner = uid; f->p_owner = po; f->p_other = pt;
        return 0;
    }
    return E_FULL;
}

int fs_create(const char *name) {
    struct fs_undo_record record;
    if (!name || !*name || strlen(name) >= NAME_LEN) return create_as(name, cur_uid, 6, 4);
    if (!prepare_undo(&record, name)) return E_NOMEM;
    int r = create_as(name, cur_uid, 6, 4);
    if (!r) commit_undo(&record); else discard_undo(&record);
    return r;
}

int fs_write(const char *name, const char *txt, int append) {
    if (!txt) return E_NOENT;
    struct file *f = find(name);
    if (!f) return E_NOENT;
    if (!allowed(f, P_W)) return E_PERM;
    u32 len = (u32)strlen(txt), base = append ? f->size : 0;
    if (len > 0xFFFFFFFFU - base - 1U) return E_NOMEM;
    u32 need = base + len + 1U;
    if (need > 0xFFFFFFC0U) return E_NOMEM;
    struct fs_undo_record record;
    if (!prepare_undo(&record, name)) return E_NOMEM;
    if (need > f->cap) {
        u32 nc = (need + 63U) & ~63U;
        char *nb = kmalloc(nc);
        if (!nb) { discard_undo(&record); return E_NOMEM; }
        if (f->data) { memcpy(nb, f->data, f->size); kfree(f->data); }
        f->data = nb; f->cap = nc;
    }
    memcpy(f->data + base, txt, len);
    f->size = base + len; f->data[f->size] = 0;
    commit_undo(&record);
    return 0;
}

int fs_read(const char *name, const char **data, u32 *size) {
    if (!data || !size) return E_NOENT;
    struct file *f = find(name);
    if (!f) return E_NOENT;
    if (!allowed(f, P_R)) return E_PERM;
    *data = f->data ? f->data : ""; *size = f->size;
    return 0;
}

int fs_delete(const char *name) {
    struct file *f = find(name);
    if (!f) return E_NOENT;
    if (!allowed(f, P_W)) return E_PERM;
    struct fs_undo_record record;
    if (!prepare_undo(&record, name)) return E_NOMEM;
    if (f->data) kfree(f->data);
    memset(f, 0, sizeof(*f));
    commit_undo(&record);
    return 0;
}

int fs_chmod(const char *name, int owner, int other) {
    if (owner < 0 || owner > 7 || other < 0 || other > 7) return E_PERM;
    struct file *f = find(name);
    if (!f) return E_NOENT;
    if (cur_uid != UID_ROOT && f->owner != cur_uid) return E_PERM;
    struct fs_undo_record record;
    if (!prepare_undo(&record, name)) return E_NOMEM;
    f->p_owner = owner & 7; f->p_other = other & 7;
    commit_undo(&record);
    return 0;
}

void fs_list(void) {
    int n = 0;

    console_color(11);
    kputs("  NAME                    OWNER    MODE    SIZE\n");
    console_color(8);
    kputs("  ----------------------  -------  ------  --------\n");
    console_color(15);

    for (int i = 0; i < MAX_FILES; i++) if (files[i].used) {
        struct file *f = &files[i];
        kprintf("  %s", f->name);
        for (int k = (int)strlen(f->name); k < 24; k++) kputc(' ');
        kprintf("%s", uid_name(f->owner));
        for (int k = (int)strlen(uid_name(f->owner)); k < 9; k++) kputc(' ');
        kprintf("%c%c  %c%c    %u B\n",
                f->p_owner & 4 ? 'r' : '-',
                f->p_owner & 2 ? 'w' : '-',
                f->p_other & 4 ? 'r' : '-',
                f->p_other & 2 ? 'w' : '-',
                f->size);
        n++;
    }

    console_color(7);
    kprintf("  %d file(s) in RAMFS\n", n);
    console_color(15);
}

const char *fs_err(int e) {
    switch (e) {
    case E_NOENT: return "file or user not found, or invalid name";
    case E_EXIST: return "file already exists";
    case E_PERM:  return "permission denied";
    case E_NOMEM: return "out of memory";
    case E_FULL:  return "file table is full";
    }
    return "error";
}

void fs_init(void) {
    memset(files, 0, sizeof(files));
    memset(fs_undo_stack, 0, sizeof(fs_undo_stack));
    fs_undo_count = 0;
    create_as("readme.txt", UID_ROOT, 6, 4);  
    { int saved = cur_uid; cur_uid = 0;
      fs_write("readme.txt", "Welcome to QuantumOS! Type 'help' to view available commands.\n", 0);
      create_as("secret.txt", UID_ROOT, 6, 0);
      fs_write("secret.txt", "Confidential data: only root can read this file.\n", 0);
      cur_uid = saved; }
    while (fs_undo_count) fs_discard_oldest_undo();
}
