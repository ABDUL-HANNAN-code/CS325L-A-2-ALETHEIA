/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ALETHEIA_COMMON_H
#define ALETHEIA_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define ALETHEIA_VERSION "1.0.0"
#define ALETHEIA_HEX_LEN 64
#define ALETHEIA_PATH_MAX 4096

/* Logging ------------------------------------------------------------- */
void vlog(const char *level, const char *fmt, ...);
void die(const char *fmt, ...);

/* Memory / strings ---------------------------------------------------- */
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t size);
char *xstrdup(const char *s);
char *xasprintf(const char *fmt, ...);
char *path_join(const char *a, const char *b);
char *trim(char *s);
void sanitize_field(char *dst, size_t cap, const char *src);
void json_escape(const char *src, char *dst, size_t cap);

/* Filesystem / time --------------------------------------------------- */
int mkdir_p(const char *path, mode_t mode);
void now_iso(char out[32]);
void now_iso_ms(char out[40]);
int file_size(const char *path, uint64_t *size);
int is_block_device(const char *path);
int same_file(const char *a, const char *b);
int write_all(int fd, const void *buf, size_t n);
int read_line(int fd, char *buf, size_t cap);
int parse_fields(char *line, char **fields, int max_fields);
int read_file(const char *path, char *buf, size_t cap);
int write_file_atomic(const char *path, const char *data);

/* Processes ----------------------------------------------------------- */
pid_t spawn_exec(char *const argv[]);
int wait_pid(pid_t pid, int *status);
int run_command(char *const argv[], int *exit_code);
char *self_dir(void);
char *sibling_bin(const char *name);

/* FIFOs --------------------------------------------------------------- */
int ensure_fifo(const char *path, mode_t mode);
int open_fifo_reader(const char *path);
int open_fifo_writer(const char *path, int timeout_ms);
int send_fifo_line(const char *path, const char *line, int timeout_ms);

#endif /* ALETHEIA_COMMON_H */
