/*
 * Messages between libendpoint (on Linux) and the coprocessor firmware (on the
 * Cortex-M4). Both sides compile this same file: this repository owns it and
 * libendpoint keeps a copy next to the firmware it embeds.
 *
 * Rules that keep old and new sides working together:
 *  - Little-endian, packed, fixed-size header followed by a payload.
 *  - Fields are only ever appended to a payload, never moved or removed.
 *    A side that receives a longer payload than it knows ignores the rest;
 *    a shorter one means the missing fields are zero.
 *  - COPRO_PROTOCOL_VERSION goes up only when a change cannot follow the
 *    rule above. HELLO tells each side which versions the other speaks.
 */
#ifndef COPROCESSOR_PROTOCOL_H
#define COPROCESSOR_PROTOCOL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPRO_PROTOCOL_VERSION 1u /* the version this file describes */
#define COPRO_PROTOCOL_MIN     1u /* the oldest version still understood */

/* The name the firmware announces its endpoint with */
#define COPRO_ENDPOINT_NAME "endpoint-coprocessor"

/* Largest message (header + payload) one transfer carries */
#define COPRO_MAX_MESSAGE 496u

enum copro_type {
    COPRO_REQUEST = 1,  /* library -> firmware, always answered by one RESPONSE */
    COPRO_RESPONSE = 2, /* firmware -> library, same request_id as the request */
    COPRO_EVENT = 3,    /* firmware -> library, unasked (a capture finished...) */
    COPRO_DATA = 4,     /* either way, one chunk of a large buffer */
};

enum copro_service {
    COPRO_SERVICE_SYSTEM = 0, /* HELLO and other housekeeping */
    COPRO_SERVICE_SIGNAL = 1, /* DigitalSignal, PulseFeedback, SignalGenerator, SignalCapture */
};

enum copro_system_command {
    COPRO_SYSTEM_HELLO = 1,
    COPRO_SYSTEM_FORGET = 2, /* a process ended: stop and free what it held */
};

enum copro_signal_command {
    COPRO_SIGNAL_OPEN = 1,     /* take a pin for a signal object */
    COPRO_SIGNAL_CLOSE = 2,    /* give it back */
    COPRO_SIGNAL_LOAD = 3,     /* copy part of the durations into the channel's buffer */
    COPRO_SIGNAL_GENERATE = 4, /* play the loaded durations; EVENT GENERATE when done */
    COPRO_SIGNAL_ABORT = 5,    /* stop what runs; its EVENT says aborted */
    COPRO_SIGNAL_CAPTURE = 6,  /* record the times of the pin's edges; EVENT CAPTURE when done */
    COPRO_SIGNAL_READ = 7,     /* fetch the edge times the last capture recorded */
};

enum copro_signal_kind {
    COPRO_SIGNAL_DIGITAL_SIGNAL = 1,
};

enum copro_status {
    COPRO_OK = 0,
    COPRO_ERR_UNKNOWN_SERVICE = -1,
    COPRO_ERR_UNKNOWN_COMMAND = -2,
    COPRO_ERR_BAD_ARGUMENT = -3,
    COPRO_ERR_BUSY = -4,
    COPRO_ERR_PROTOCOL = -5,  /* no common protocol version, or a bad header */
    COPRO_ERR_TOO_LARGE = -6,
};

enum copro_chip {
    COPRO_CHIP_STM32MP15 = 1,
    COPRO_CHIP_MA35D1 = 2,
};

#define COPRO_CHANNEL_NONE 0xFFu

/* Every message starts with this header (16 bytes) */
typedef struct __attribute__((packed)) {
    uint8_t protocol;    /* COPRO_PROTOCOL_VERSION of the sender */
    uint8_t type;        /* copro_type */
    uint8_t service;     /* copro_service */
    uint8_t command;     /* depends on the service */
    uint8_t channel;     /* which signal object, or COPRO_CHANNEL_NONE */
    uint8_t flags;       /* 0 for now */
    int16_t status;      /* RESPONSE: copro_status. Otherwise 0. */
    uint32_t request_id; /* chosen by the library, copied into the response */
    uint16_t length;     /* payload bytes after the header */
    uint16_t reserved;   /* 0 */
} copro_header;

/* SYSTEM / HELLO request payload */
typedef struct __attribute__((packed)) {
    uint16_t protocol_min; /* versions the library speaks */
    uint16_t protocol_max;
} copro_hello_request;

/* SYSTEM / HELLO response payload */
typedef struct __attribute__((packed)) {
    uint16_t protocol_min; /* versions the firmware speaks */
    uint16_t protocol_max;
    uint8_t chip;          /* copro_chip */
    uint8_t version_major; /* firmware version */
    uint8_t version_minor;
    uint8_t version_patch;
    uint32_t core_clock_hz;  /* coprocessor clock */
    uint32_t timer_clock_hz; /* clock of the timers the signal classes use */
    uint32_t max_message;    /* largest message it accepts */
    uint32_t buffer_bytes;   /* memory available for signal buffers */
    uint32_t uptime_ms;      /* time since the coprocessor started */
    char build[16];          /* build id, NUL-padded */
} copro_hello_response;

/* SYSTEM / FORGET request payload: sent by a process that found another one ended */
typedef struct __attribute__((packed)) {
    uint32_t address; /* the ended process's endpoint address */
} copro_forget_request;

/*
 * SIGNAL service. The header's channel field names the channel the OPEN
 * response gave. Durations travel as timer ticks: the library converts
 * nanoseconds with the timer clock and prescaler, so the M4 never divides.
 */

/* SIGNAL / OPEN request (channel field: COPRO_CHANNEL_NONE) */
typedef struct __attribute__((packed)) {
    uint16_t pin;         /* port * 16 + line */
    uint8_t kind;     /* copro_signal_kind */
    uint8_t reserved; /* 0. The pin is an input (not driven) until the first GENERATE. */
} copro_signal_open_request;

/* SIGNAL / OPEN response */
typedef struct __attribute__((packed)) {
    uint8_t channel;          /* use in the header from now on */
    uint8_t alternate;        /* the pin function the library sets before using it */
    uint8_t timer_bits;       /* 32 or 16 */
    uint8_t reserved;
    uint32_t timer_clock_hz;  /* before the prescaler */
    uint32_t capacity;        /* durations the channel's buffer holds */
    uint32_t min_ticks;       /* shortest duration, in timer ticks */
    uint32_t max_ticks;       /* longest duration, in ticks after the prescaler */
} copro_signal_open_response;

/* SIGNAL / OPEN answer with COPRO_ERR_BUSY: who holds the pin, so the
   library can free it if that process has ended */
typedef struct __attribute__((packed)) {
    uint32_t owner; /* the holder's endpoint address */
} copro_signal_busy_response;

/* SIGNAL / LOAD request: followed by up to COPRO_SIGNAL_LOAD_MAX uint32 tick counts */
typedef struct __attribute__((packed)) {
    uint32_t offset; /* index of the first duration in this chunk */
} copro_signal_load_request;

#define COPRO_SIGNAL_LOAD_MAX ((COPRO_MAX_MESSAGE - 16u - 4u) / 4u)

/* Each duration is at least this much shorter than one turn of the timer's
   counter, so the end of a signal is never mistaken for the edge before */
#define COPRO_SIGNAL_GUARD_TICKS 2048u

/* SIGNAL / GENERATE request */
typedef struct __attribute__((packed)) {
    uint32_t count;     /* durations to play, from index 0 */
    uint16_t prescaler; /* timer clock divided by prescaler + 1 */
    uint8_t start_high; /* level during the first duration */
    uint8_t reserved;
} copro_signal_generate_request;

/* SIGNAL / GENERATE event: the signal ended */
typedef struct __attribute__((packed)) {
    uint8_t end_high; /* level the pin holds now */
    uint8_t aborted;  /* 1 if ABORT or CLOSE stopped it */
    uint16_t reserved;
    uint32_t played;  /* durations completed */
} copro_signal_generate_event;

/* Which edge a capture starts at */
enum copro_signal_edge {
    COPRO_SIGNAL_EDGE_RISING = 1,
    COPRO_SIGNAL_EDGE_FALLING = 2,
    COPRO_SIGNAL_EDGE_ANY = 3,
};

/* SIGNAL / CAPTURE request. The pin becomes an input (not driven) and the
   timer records the time of each edge, from the first edge of the kind
   asked. Times count from the start of the capture and never wrap: the
   library picks the prescaler so the timeout fits in 32 bits. */
typedef struct __attribute__((packed)) {
    uint32_t edges;     /* edge times to record, at most the capacity - 1 */
    uint32_t timeout;   /* ticks after the prescaler; the capture ends then */
    uint16_t prescaler; /* timer clock divided by prescaler + 1 */
    uint8_t first_edge; /* copro_signal_edge */
    uint8_t reserved;
} copro_signal_capture_request;

/* SIGNAL / CAPTURE event: the capture ended */
typedef struct __attribute__((packed)) {
    uint8_t start_high; /* level after the first recorded edge */
    uint8_t aborted;    /* 1 if ABORT or CLOSE stopped it */
    uint8_t overrun;    /* 1 if edges came too close together and some were lost */
    uint8_t reserved;
    uint32_t captured;  /* edge times recorded: all asked, or fewer at the timeout */
} copro_signal_capture_event;

/* SIGNAL / READ request; the response is uint32 edge times, in ticks after
   the prescaler from the start of the capture */
typedef struct __attribute__((packed)) {
    uint32_t offset; /* index of the first edge time */
    uint32_t count;  /* at most COPRO_SIGNAL_READ_MAX */
} copro_signal_read_request;

#define COPRO_SIGNAL_READ_MAX ((COPRO_MAX_MESSAGE - 16u) / 4u)

/*
 * Kept in the firmware file itself (section .coprocessor_info), so the
 * library can tell which firmware a file holds without starting it.
 */
#define COPRO_INFO_MAGIC 0x4F525043u /* "CPRO" */

typedef struct __attribute__((packed)) {
    uint32_t magic; /* COPRO_INFO_MAGIC */
    uint8_t chip;
    uint8_t version_major;
    uint8_t version_minor;
    uint8_t version_patch;
    uint16_t protocol_min;
    uint16_t protocol_max;
    char build[16];
} copro_info;

#ifdef __cplusplus
}
#endif

#endif /* COPROCESSOR_PROTOCOL_H */
