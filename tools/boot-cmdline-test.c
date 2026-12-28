/* Test Vigil's boot decisions without launching services or touching the host. */
#include <assert.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static const char *cmdline, *cursor;
static int have_bastion, read_error, opened;

static int mock_open(const char *path, int flags, ...)
{
    assert(!opened && !strcmp(path, "/proc/cmdline") && flags == O_RDONLY);
    if (!cmdline) return -1;
    cursor = cmdline;
    opened = 1;
    return 3;
}

static ssize_t mock_read(int fd, void *buf, size_t size)
{
    assert(opened && fd == 3);
    size_t n = strlen(cursor);
    if (!n && read_error) return -1;
    if (n > 5) n = 5; /* Split "quietish" just after "quiet". */
    if (n > size) n = size;
    memcpy(buf, cursor, n);
    cursor += n;
    return (ssize_t)n;
}

static int mock_close(int fd)
{
    assert(opened && fd == 3);
    opened = 0;
    return 0;
}

static int mock_access(const char *path, int mode)
{
    assert(!strcmp(path, "/bin/bastion") && mode == X_OK);
    return have_bastion ? 0 : -1;
}

#define open mock_open
#define read mock_read
#define close mock_close
#define access mock_access
#define main vigil_program_main
#include "../user/bin/vigil/main.c"
#undef main
#undef access
#undef close
#undef read
#undef open

static void check_boot(const char *line, int bastion, const char *mode,
                       int quiet, int live)
{
    int is_live = -1;
    cmdline = line;
    have_bastion = bastion;
    read_boot_options(&is_live);
    assert(!opened && !strcmp(s_boot_mode, mode));
    assert(s_quiet == quiet && is_live == live);
}

int main(void)
{
    service_t probe = { .cmdline_tok = "selftest" };
    service_t greeter = { .mode = "graphical" };
    service_t always = {0};

    check_boot("quietish aegis_live=0 reboot=graphical log=selftest", 0, "text", 0, 0);
    assert(!service_matches_boot(&probe) && !boot_has_token("selftest"));
    assert(!service_matches_boot(&greeter) && service_matches_boot(&always));
    check_boot("boot=text\tquiet  selftest\raegis_live=1\n", 1, "text", 1, 1);
    assert(service_matches_boot(&probe) && boot_has_token("selftest"));
    strcpy(probe.mode, "graphical");
    assert(!service_matches_boot(&probe));
    check_boot("boot=text boot=graphical selftest", 0, "graphical", 0, 0);
    assert(service_matches_boot(&probe) && service_matches_boot(&greeter));
    cmdline = "boot=text"; /* Service selection uses the same snapshot as the mode. */
    assert(service_matches_boot(&probe) && !boot_has_token("selftest"));
    check_boot("boot=graphical boot=text", 0, "graphical", 0, 0);
    assert(!service_matches_boot(&probe) && service_matches_boot(&greeter));
    check_boot("boot=textual aegis_live=10 xquiet", 1, "graphical", 0, 0);
    check_boot("boot=graphicalx aegis_live quiet=1", 0, "text", 0, 0);
    check_boot("debug=aegis_live=1 quiet", 1, "graphical", 1, 0);
    check_boot("", 0, "text", 0, 0);
    check_boot(NULL, 1, "graphical", 0, 0);
    assert(!boot_has_token("recovery_auto"));

    cmdline = "recovery log=recovery_auto recovery_auto=0 recovery_auto_extra";
    assert(!boot_has_token("recovery_auto"));
    cmdline = "recovery\vrecovery_auto\f";
    assert(boot_has_token("recovery_auto"));
    assert(!cmdline_has_token("   ", ""));
    assert(!cmdline_has_token("smp_sched smp_stressful", "smp_stress"));
    assert(cmdline_has_token("smp_stressful smp_stress", "smp_stress"));

    read_error = 1;
    check_boot("boot=graphical quiet aegis_live=1 recovery_auto selftest", 0, "text", 0, 0);
    assert(!s_cmdline[0] && !boot_has_token("recovery_auto"));
    read_error = 0;
    char long_line[BOOT_CMDLINE_SIZE + 32];
    memset(long_line, ' ', sizeof(long_line));
    /* The last fitting line is valid. One more byte invalidates even early flags. */
    const char flags[] = "boot=graphical quiet aegis_live=1 selftest recovery_auto";
    memcpy(long_line, flags, sizeof flags - 1);
    long_line[BOOT_CMDLINE_SIZE - 1] = '\0';
    check_boot(long_line, 0, "graphical", 1, 1);
    assert(service_matches_boot(&probe) && boot_has_token("recovery_auto"));
    strcpy(long_line + BOOT_CMDLINE_SIZE - 1, " ");
    check_boot(long_line, 0, "text", 0, 0);
    assert(!s_cmdline[0] && !boot_has_token("recovery_auto"));

    memset(long_line, ' ', sizeof(long_line));
    strcpy(long_line + BOOT_CMDLINE_SIZE - strlen("recovery_auto"), "recovery_auto=0");
    cmdline = long_line;
    assert(!boot_has_token("recovery_auto") && !opened);
    puts("boot cmdline: PASS");
}
