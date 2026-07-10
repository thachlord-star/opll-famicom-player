/*
 * WebAssembly adapter for Nuke.YKT's GPLv2-or-later YM2413 core.
 * Build together with opll.c using the command in README.md.
 */
#include <stdint.h>
#include "opll.h"

void *memset(void *dst, int c, unsigned long n){
  uint8_t *p = (uint8_t *)dst;
  while (n--) *p++ = (uint8_t)c;
  return dst;
}

static opll_t chip;
static int32_t output_pair[2];
static int32_t frame[9];

static int serial_slot_channel(uint32_t cycle){
  switch (cycle){
    case 0: return 6;
    case 1: return 7;
    case 2: return 8;
    case 6: return 0;
    case 7: return 1;
    case 8: return 2;
    case 12: return 3;
    case 13: return 4;
    case 14: return 5;
    default: return -1;
  }
}

static int rhythm_slot_channel(uint32_t cycle){
  switch (cycle){
    case 0:
    case 5: return 0; /* BD */
    case 16:
    case 3: return 1; /* HH */
    case 17:
    case 4:
    case 9:
    case 10: return 2; /* TOM */
    case 1: return 3; /* SD */
    case 2: return 4; /* CY */
    default: return -1;
  }
}

uint32_t opll_frame_ptr(void){ return (uint32_t)(unsigned long)frame; }

void opll_reset(uint32_t chip_type){
  OPLL_Reset(&chip, chip_type);
  memset(frame, 0, sizeof(frame));
}

void opll_write(uint32_t port, uint32_t data){ OPLL_Write(&chip, port, (uint8_t)data); }
uint32_t opll_cycles(void){ return chip.cycles; }

int32_t opll_clock_frame(uint32_t rhythm_reg){
  int32_t rhythm[5] = {0, 0, 0, 0, 0};
  int32_t acc = 0;
  int i;

  memset(frame, 0, sizeof(frame));
  for (i = 0; i < 18; i++){
    uint32_t cycle = (chip.cycles + 17) % 18;
    int channel;
    OPLL_Clock(&chip, output_pair);
    acc += output_pair[0] + output_pair[1];
    channel = serial_slot_channel(cycle);
    if (channel >= 0) frame[channel] = output_pair[0];
    if (rhythm_reg & 0x20){
      channel = rhythm_slot_channel(cycle);
      if (channel >= 0) rhythm[channel] += output_pair[1];
    }
  }

  if (rhythm_reg & 0x20){
    frame[6] = rhythm[0];
    frame[7] = rhythm[1] + rhythm[3];
    frame[8] = rhythm[2] + rhythm[4];
  }
  return acc;
}
