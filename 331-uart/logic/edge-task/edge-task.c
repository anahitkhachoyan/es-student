#include "edge-task/edge-task.h"

#include "systime/systime.h"

#include <stddef.h>

#define EMPTY_V 0.05f
#define RISE_V 2.0f
#define FULL_V 3.2f
#define FALL_V 1.3f
#define TIMEOUT_US 2000000

typedef enum {
    EDGE_STATE_IDLE,
    EDGE_STATE_DISCHARGE,
    EDGE_STATE_RISE,
    EDGE_STATE_CHARGE,
    EDGE_STATE_FALL,
} edge_state_t;

static edge_state_t state = EDGE_STATE_IDLE;
static platform_line_mode_t line_mode;
static edge_task_callback_t callback;
static uint64_t phase_start_us;
static uint32_t rise_us;

static void enter(edge_state_t next, bool high)
{
    platform_line_set(line_mode, high);
    phase_start_us = systime_us();
    state = next;
}

// Функцию результата вызываем последней: она сама может запустить следующий замер
static void finish(bool ok, uint32_t rise, uint32_t fall)
{
    state = EDGE_STATE_IDLE;
    if (callback != NULL)
    {
        callback(line_mode, ok, rise, fall);
    }
}

bool edge_task_start(platform_line_mode_t mode, edge_task_callback_t on_done)
{
    if (state != EDGE_STATE_IDLE)
    {
        return false;
    }

    line_mode = mode;
    callback = on_done;
    enter(EDGE_STATE_DISCHARGE, false);
    return true;
}

void edge_task_handle(void)
{
    if (state == EDGE_STATE_IDLE)
    {
        return;
    }

    uint32_t elapsed_us = (uint32_t)(systime_us() - phase_start_us);
    float volts = platform_voltage_read();

    switch (state)
    {
    case EDGE_STATE_IDLE:
        break;

    case EDGE_STATE_DISCHARGE:
        if (volts < EMPTY_V)
        {
            enter(EDGE_STATE_RISE, true);
        }
        else if (elapsed_us > TIMEOUT_US)
        {
            finish(false, 0, 0);
        }
        break;

    case EDGE_STATE_RISE:
        if (volts > RISE_V)
        {
            rise_us = elapsed_us;
            enter(EDGE_STATE_CHARGE, true);
        }
        else if (elapsed_us > TIMEOUT_US)
        {
            finish(false, 0, 0);
        }
        break;

    case EDGE_STATE_CHARGE:
        if (volts > FULL_V)
        {
            enter(EDGE_STATE_FALL, false);
        }
        else if (elapsed_us > TIMEOUT_US)
        {
            finish(false, 0, 0);
        }
        break;

    case EDGE_STATE_FALL:
        if (volts < FALL_V)
        {
            finish(true, rise_us, elapsed_us);
        }
        else if (elapsed_us > TIMEOUT_US)
        {
            finish(false, 0, 0);
        }
        break;
    }
}