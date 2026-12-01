#include "api-commands.h"
#include "api.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <errno.h>
#include "device/device.h"
#include "firmware.h"
#include "platform/platform.h"
#include "profiling/profiling.h"
#include "led-task.h"
#include "button-task.h"
#include "pi-task.h"
#include "edge-task/edge-task.h"
#include "uart-task/uart-task.h"
#include "block-task/block-task.h"

#define ECHO_TEXT_MAX 32
#define BLOCK_SIZE 64
#define BAUD_DEFAULT 115200
#define BAUD_SHIFT_MAX 50
#define SCOPE_BAUD_MIN 9600
#define SCOPE_BAUD_MAX 115200
#define SCOPE_TEXT_MAX 4
#define SCOPE_PER_LINE 16

static bool parse_u32(const char *str, uint32_t *out_value)
{
    if (str == NULL || *str == '\0')
    {
        return false;
    }

    if (*str == '-' || *str == '+')
    {
        return false;
    }

    char *endptr;
    errno = 0;
    unsigned long val = strtoul(str, &endptr, 10);

    if (errno != 0 || *endptr != '\0')
    {
        return false;
    }

    *out_value = (uint32_t)val;
    return true;
}

static void print_led_status(void)
{
    char buf[64];
    led_task_get_status_str(buf, sizeof(buf));
    printf("%s\n", buf);
}

static void cmd_info(const command_t *cmd)
{
    (void)cmd;
    device_info_t info;
    device_get_info(&info);

    printf("name: %s\n", FIRMWARE_NAME);
    printf("version: %s\n", FIRMWARE_VERSION);
    printf("project: %s\n", FIRMWARE_PROJECT);
    printf("repo: %s\n", info.repo);
    printf("board: %s\n", info.board);
    printf("serial: %s\n", info.serial);
    printf("chip: manufacturer 0x%03x, part 0x%04x, revision %u\n",
           (unsigned)info.manufacturer, (unsigned)info.part, (unsigned)info.revision);
    printf("pico-sdk: %s\n", info.sdk_version);
}

static void cmd_uptime(const command_t *cmd)
{
    (void)cmd;
    printf("uptime: %llu ms\n", (unsigned long long)api_get_uptime());
}

static void cmd_profiling(const command_t *cmd)
{
    (void)cmd;
#if PROFILING_ENABLED
    profiling_result_t res;
    for (uint32_t i = 0; i < PROFILING_MAX_STOPWATCHES; i++)
    {
        if (profiling_get(i, &res))
        {
            printf("%-10s count %-10u mean %.2f us  max %u us\n",
                   res.name,
                   (unsigned)res.count,
                   res.mean_us,
                   (unsigned)res.max_us);
        }
    }
#else
    printf("profiling is disabled in this build\n");
#endif
}

static void cmd_profiling_reset(const command_t *cmd)
{
    (void)cmd;
#if PROFILING_ENABLED
    profiling_reset();
    printf("profiling reset\n");
#else
    printf("profiling is disabled in this build\n");
#endif
}

static void print_bytes(const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; i++)
    {
        printf("%c", isprint(data[i]) ? data[i] : '.');
    }
}

static void print_errors(uint32_t errors)
{
    if (errors == 0)
    {
        printf("err: none");
        return;
    }

    printf("err:");
    if (errors & PLATFORM_UART_FE)
    {
        printf(" FE");
    }
    if (errors & PLATFORM_UART_PE)
    {
        printf(" PE");
    }
    if (errors & PLATFORM_UART_BE)
    {
        printf(" BE");
    }
    if (errors & PLATFORM_UART_OE)
    {
        printf(" OE");
    }
}

static bool text_arg_ok(const command_t *cmd, const char *name)
{
    if (cmd->argc != 1)
    {
        printf("error: usage %s <text>\n", name);
        return false;
    }

    if (strlen(cmd->argv[0]) > ECHO_TEXT_MAX)
    {
        printf("error: text longer than %u\n", (unsigned)ECHO_TEXT_MAX);
        return false;
    }

    return true;
}

static void print_edge(platform_line_mode_t mode, bool ok, uint32_t rise_us, uint32_t fall_us)
{
    const char *name = mode == PLATFORM_LINE_PUSH_PULL ? "pp" : "od";

    if (!ok)
    {
        printf("edge %s: timeout\n", name);
        return;
    }

    printf("edge %s: rise %.1f ms, fall %.1f ms\n", name, (double)rise_us / 1000.0, (double)fall_us / 1000.0);
}

static void cmd_edge(const command_t *cmd)
{
    platform_line_mode_t mode;

    if (cmd->argc == 1 && strcmp(cmd->argv[0], "pp") == 0)
    {
        mode = PLATFORM_LINE_PUSH_PULL;
    }
    else if (cmd->argc == 1 && strcmp(cmd->argv[0], "od") == 0)
    {
        mode = PLATFORM_LINE_OPEN_DRAIN;
    }
    else
    {
        printf("error: usage edge pp|od\n");
        return;
    }

    if (!edge_task_start(mode, print_edge))
    {
        printf("error: edge is busy\n");
    }
}

static void cmd_loop(const command_t *cmd)
{
    if (cmd->argc == 1 && strcmp(cmd->argv[0], "internal") == 0)
    {
        platform_uart_loop_set(true);
    }
    else if (cmd->argc == 1 && strcmp(cmd->argv[0], "pins") == 0)
    {
        platform_uart_loop_set(false);
    }
    else
    {
        printf("error: usage loop internal|pins\n");
        return;
    }

    printf("loop: %s\n", cmd->argv[0]);
}

static void print_echo(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("rx: ");
    print_bytes(data, size);
    printf(" ");
    print_errors(errors);
    printf("\n");
}

static void cmd_echo(const command_t *cmd)
{
    if (!text_arg_ok(cmd, "echo"))
    {
        return;
    }

    const char *text = cmd->argv[0];
    if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART0, (const uint8_t *)text, strlen(text), print_echo))
    {
        printf("error: uart is busy\n");
    }
}

static void print_link_back(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("1->0: ");
    print_bytes(data, size);
    printf(" ");
    print_errors(errors);
    printf("\n");
}

static void print_link_forth(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("0->1: ");
    print_bytes(data, size);
    printf(" ");
    print_errors(errors);
    printf("\n");

    uart_task_start(PLATFORM_UART1, PLATFORM_UART0, data, size, print_link_back);
}

static void cmd_link(const command_t *cmd)
{
    if (!text_arg_ok(cmd, "link"))
    {
        return;
    }

    const char *text = cmd->argv[0];
    if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART1, (const uint8_t *)text, strlen(text), print_link_forth))
    {
        printf("error: uart is busy\n");
    }
}

static void cmd_baud_shift(const command_t *cmd)
{
    long percent = 0;
    char *end = NULL;

    if (cmd->argc == 1)
    {
        errno = 0;
        percent = strtol(cmd->argv[0], &end, 10);
    }

    if (cmd->argc != 1 || errno != 0 || end == cmd->argv[0] || *end != '\0')
    {
        printf("error: usage baud_shift <percent>\n");
        return;
    }

    if (percent < -BAUD_SHIFT_MAX || percent > BAUD_SHIFT_MAX)
    {
        printf("error: percent must be -%d..%d\n", BAUD_SHIFT_MAX, BAUD_SHIFT_MAX);
        return;
    }

    uint32_t baud = (uint32_t)((uint64_t)BAUD_DEFAULT * (uint64_t)(100 + percent) / 100);
    printf("baud_shift: uart1 %u baud\n", (unsigned)platform_uart_baud_set(PLATFORM_UART1, baud));
}

static const char text_line[] = "0123456789ABCDEFGHIJKLMNOPQRSTUV";

static void print_text(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("text: %u chars ", (unsigned)size);
    print_bytes(data, size);
    printf(" ");
    print_errors(errors);
    printf("\n");
}

static void cmd_text(const command_t *cmd)
{
    (void)cmd;
    if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0, (const uint8_t *)text_line, strlen(text_line), print_text))
    {
        printf("error: uart is busy\n");
    }
}

static bool parse_parity(const char *name, platform_parity_t *parity)
{
    if (strcmp(name, "none") == 0)
    {
        *parity = PLATFORM_PARITY_NONE;
    }
    else if (strcmp(name, "even") == 0)
    {
        *parity = PLATFORM_PARITY_EVEN;
    }
    else if (strcmp(name, "odd") == 0)
    {
        *parity = PLATFORM_PARITY_ODD;
    }
    else
    {
        return false;
    }

    return true;
}

static void cmd_parity(const command_t *cmd)
{
    platform_parity_t rx_parity;
    platform_parity_t tx_parity;

    if (cmd->argc != 2 || !parse_parity(cmd->argv[0], &rx_parity) || !parse_parity(cmd->argv[1], &tx_parity))
    {
        printf("error: usage parity none|even|odd none|even|odd\n");
        return;
    }

    platform_uart_parity_set(PLATFORM_UART0, rx_parity);
    platform_uart_parity_set(PLATFORM_UART1, tx_parity);
    printf("parity: uart0 %s, uart1 %s\n", cmd->argv[0], cmd->argv[1]);
}

static uint8_t block_data[BLOCK_SIZE];
static const char *block_mode;

static void print_block(const uint8_t *data, size_t size, uint32_t errors)
{
    platform_uart_rx_irq_set(false);

    bool match = size > 0 && size <= BLOCK_SIZE && memcmp(data, block_data, size) == 0;
    printf("block %s: %u/%u %s, ", block_mode, (unsigned)size, (unsigned)BLOCK_SIZE, match ? "match" : "mismatch");
    print_errors(errors);
    printf("\n");
}

static void cmd_block(const command_t *cmd)
{
    bool use_irq;

    if (cmd->argc == 1 && strcmp(cmd->argv[0], "irq") == 0)
    {
        use_irq = true;
    }
    else if (cmd->argc == 1 && strcmp(cmd->argv[0], "poll") == 0)
    {
        use_irq = false;
    }
    else
    {
        printf("error: usage block irq|poll\n");
        return;
    }

    for (size_t i = 0; i < BLOCK_SIZE; i++)
    {
        block_data[i] = (uint8_t)i;
    }

    block_mode = cmd->argv[0];
    platform_uart_rx_irq_set(use_irq);

    if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0, block_data, BLOCK_SIZE, print_block))
    {
        platform_uart_rx_irq_set(false);
        printf("error: uart is busy\n");
    }
}

static uint32_t scope_baud;
static uint8_t scope_rx[UART_TASK_MAX];
static size_t scope_rx_size;
static uint32_t scope_errors;

static void print_scope_rx(const uint8_t *data, size_t size, uint32_t errors)
{
    scope_rx_size = size < sizeof(scope_rx) ? size : sizeof(scope_rx);
    memcpy(scope_rx, data, scope_rx_size);
    scope_errors = errors;
}

static void print_scope(const uint16_t *samples, uint32_t count, uint32_t time_us)
{
    (void)time_us;
    platform_uart_baud_set(PLATFORM_UART0, BAUD_DEFAULT);
    platform_uart_baud_set(PLATFORM_UART1, BAUD_DEFAULT);

    printf("scope: %u samples, %u Hz, %u baud, uart1 ", (unsigned)count, (unsigned)PLATFORM_SAMPLE_RATE_HZ,
           (unsigned)scope_baud);
    print_bytes(scope_rx, scope_rx_size);
    printf(" ");
    print_errors(scope_errors);
    printf("\n");

    for (uint32_t i = 0; i < count; i += SCOPE_PER_LINE)
    {
        for (uint32_t j = i; j < i + SCOPE_PER_LINE && j < count; j++)
        {
            printf(j == i ? "%u" : " %u", (unsigned)samples[j]);
        }
        printf("\n");
    }

    printf("scope: end\n");
}

static void cmd_scope(const command_t *cmd)
{
    uint32_t baud = 0;

    if (cmd->argc != 2 || !parse_u32(cmd->argv[0], &baud) || baud < SCOPE_BAUD_MIN || baud > SCOPE_BAUD_MAX ||
        strlen(cmd->argv[1]) > SCOPE_TEXT_MAX)
    {
        printf("error: usage scope <baud> <text>\n");
        return;
    }

    scope_baud = baud;
    scope_rx_size = 0;
    scope_errors = 0;
    platform_uart_baud_set(PLATFORM_UART0, baud);
    platform_uart_baud_set(PLATFORM_UART1, baud);

    if (!block_task_start(PLATFORM_BLOCK_MAX, print_scope))
    {
        platform_uart_baud_set(PLATFORM_UART0, BAUD_DEFAULT);
        platform_uart_baud_set(PLATFORM_UART1, BAUD_DEFAULT);
        printf("error: adc busy\n");
        return;
    }

    const char *text = cmd->argv[1];
    if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART1, (const uint8_t *)text, strlen(text), print_scope_rx))
    {
        printf("error: uart is busy\n");
    }
}

static void cmd_led_enable(const command_t *cmd)
{
    (void)cmd;
    led_task_set_state(LED_STATE_ON);
    print_led_status();
}

static void cmd_led_disable(const command_t *cmd)
{
    (void)cmd;
    led_task_set_state(LED_STATE_OFF);
    print_led_status();
}

static void cmd_led_blink(const command_t *cmd)
{
    (void)cmd;
    led_task_set_state(LED_STATE_BLINK);
    print_led_status();
}

static void cmd_led_period(const command_t *cmd)
{
    if (cmd->argc != 1)
    {
        printf("error: usage led_period <period_ms>\n");
        return;
    }

    uint32_t new_period = 0;
    if (!parse_u32(cmd->argv[0], &new_period))
    {
        printf("error: usage led_period <period_ms>\n");
        return;
    }

    if (new_period == 0)
    {
        printf("error: period_ms must be greater than 0\n");
        return;
    }

    led_task_set_period_ms(new_period);
    if (led_task_get_state() == LED_STATE_BLINK)
    {
        led_task_set_state(LED_STATE_BLINK);
    }
    print_led_status();
}

static void cmd_button(const command_t *cmd)
{
    (void)cmd;
    const char *status_str = button_task_is_pressed() ? "pressed" : "released";
    printf("button: %s, presses %u\n", status_str, (unsigned)button_task_get_press_count());
}

static void cmd_pi_start(const command_t *cmd)
{
    uint32_t terms = 1000000;

    if (cmd->argc > 1)
    {
        printf("error: usage pi_start [terms]\n");
        return;
    }

    if (cmd->argc == 1)
    {
        if (strcmp(cmd->argv[0], "0") == 0)
        {
            printf("error: terms must be greater than 0\n");
            return;
        }

        if (!parse_u32(cmd->argv[0], &terms) || terms == 0)
        {
            printf("error: usage pi_start [terms]\n");
            return;
        }
    }

    if (!pi_task_start(terms))
    {
        printf("error: pi is busy\n");
        return;
    }

    printf("pi: started, %u terms\n", (unsigned)terms);
}

static void cmd_pi(const command_t *cmd)
{
    (void)cmd;
    pi_state_t state = pi_task_get_state();

    if (state == PI_STATE_NOT_STARTED)
    {
        printf("pi: not started\n");
    }
    else if (state == PI_STATE_RUNNING)
    {
        printf("pi: running\n");
    }
    else if (state == PI_STATE_READY)
    {
        double pi_val = 0.0;
        uint64_t dur_ms = 0;
        pi_task_get_result(&pi_val, NULL, &dur_ms);
        printf("pi: %.9f in %llu ms\n", pi_val, (unsigned long long)dur_ms);
    }
}

const api_command_t api_commands[] = {
    { "info",            "device passport",                          cmd_info },
    { "uptime",          "time since reset",                         cmd_uptime },
    { "profiling",       "profiling results for all stopwatches",    cmd_profiling },
    { "profiling_reset", "reset profiling stopwatches",              cmd_profiling_reset },
    { "led_enable",      "turn on led",                              cmd_led_enable },
    { "led_disable",     "turn off led",                             cmd_led_disable },
    { "led_blink",       "blink led",                                cmd_led_blink },
    { "led_period",      "set blink period: led_period <period_ms>", cmd_led_period },
    { "button",          "button status and press count",            cmd_button },
    { "pi_start",        "start pi calculation: pi_start [terms]",   cmd_pi_start },
    { "pi",              "get pi calculation status or result",      cmd_pi },
    { "edge",            "rise and fall of the RC line: edge pp|od", cmd_edge },
    { "loop",            "UART0 loopback: loop internal|pins",       cmd_loop },
    { "echo",            "text through UART0 and back: echo <text>", cmd_echo },
    { "link",            "text from UART0 to UART1 and back: link <text>", cmd_link },
    { "baud_shift",      "shift UART1 baud rate: baud_shift <percent>", cmd_baud_shift },
    { "text",            "32 characters from UART1 to UART0",        cmd_text },
    { "parity",          "parity of UART0 and UART1: parity <rx> <tx>", cmd_parity },
    { "block",           "64 bytes from UART1 to UART0: block irq|poll", cmd_block },
    { "scope",           "UART0 line on ADC: scope <baud> <text>",   cmd_scope },
};

const uint32_t api_command_count = sizeof(api_commands) / sizeof(api_commands[0]);