typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int i32;
typedef float f32;

void *memset(void *dst, int c, unsigned long n){
  u8 *p = (u8 *)dst;
  while (n--) *p++ = (u8)c;
  return dst;
}

typedef struct { u8 start, divider, decay; } Env;
typedef struct {
  u8 regs[4], enabled, seq, sweepDivider, sweepReload;
  u16 length, timer, period;
  Env env;
} Pulse;
typedef struct {
  u8 regs[4], enabled, seq, linearReload;
  u16 length, timer, period, linear;
} Tri;
typedef struct {
  u8 regs[4], enabled;
  u16 length, timer, period;
  u16 lfsr;
  Env env;
} Noise;
typedef struct {
  u8 regs[4], enabled, irq, output, buffer, bufferEmpty, shift, bits, silence;
  u16 timer, period, sampleAddr, sampleLen, addr, bytes;
} Dmc;
typedef struct {
  u32 cycles, frameCycle;
  u8 frameMode5, frameIrqInhibit;
  Pulse pulse[2];
  Tri tri;
  Noise noise;
  Dmc dmc;
} Apu;

static const u8 lengthTable[32] = {
  10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,
  12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30
};
static const u16 noisePeriods[16] = {4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068};
static const u16 dmcPeriods[16] = {428,380,340,320,286,254,226,214,190,160,142,128,106,84,72,54};
static const u8 dutyTable[4][8] = {
  {0,1,0,0,0,0,0,0}, {0,1,1,0,0,0,0,0},
  {0,1,1,1,1,0,0,0}, {1,0,0,1,1,1,1,1}
};
static const u8 triSeq[32] = {15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};

static Apu apu;
static u8 dmcMemory[0x10000];
static f32 scope[5];

static u16 timerLoHi(u8 lo, u8 hi){ return (u16)(((hi & 7) << 8) | lo); }
static void updatePulsePeriod(Pulse *p){ p->period = timerLoHi(p->regs[2], p->regs[3]); }
static void updateTriPeriod(void){ apu.tri.period = timerLoHi(apu.tri.regs[2], apu.tri.regs[3]); }

static void clockEnvelope(Env *env, u8 reg){
  if (env->start){ env->start = 0; env->decay = 15; env->divider = reg & 15; }
  else if (!env->divider){
    env->divider = reg & 15;
    if (!env->decay){ if (reg & 0x20) env->decay = 15; }
    else env->decay--;
  } else env->divider--;
}
static u8 envelopeVolume(const Env *env, u8 reg){ return (reg & 0x10) ? (reg & 15) : env->decay; }
static i32 pulseTarget(int index){
  const Pulse *p = &apu.pulse[index];
  u8 shift = p->regs[1] & 7;
  if (!shift) return p->period;
  i32 change = p->period >> shift;
  return (p->regs[1] & 8) ? (i32)p->period - change - (index == 0 ? 1 : 0) : (i32)p->period + change;
}
static int pulseMuted(int index){ i32 target = pulseTarget(index); return apu.pulse[index].period < 8 || target > 0x7ff || target < 0; }
static void clockSweep(int index){
  Pulse *p = &apu.pulse[index];
  u8 reg = p->regs[1], period = (reg >> 4) & 7;
  if (!p->sweepDivider){
    if ((reg & 0x80) && (reg & 7) && !pulseMuted(index)){
      p->period = (u16)pulseTarget(index) & 0x7ff;
      p->regs[2] = p->period & 0xff;
      p->regs[3] = (p->regs[3] & 0xf8) | (p->period >> 8);
    }
    p->sweepDivider = period;
  } else p->sweepDivider--;
  if (p->sweepReload){ p->sweepReload = 0; p->sweepDivider = period; }
}
static void clockLength(void){
  int i;
  for (i = 0; i < 2; i++) if (!(apu.pulse[i].regs[0] & 0x20) && apu.pulse[i].length) apu.pulse[i].length--;
  if (!(apu.tri.regs[0] & 0x80) && apu.tri.length) apu.tri.length--;
  if (!(apu.noise.regs[0] & 0x20) && apu.noise.length) apu.noise.length--;
}
static void clockLinear(void){
  Tri *t = &apu.tri;
  if (t->linearReload) t->linear = t->regs[0] & 0x7f;
  else if (t->linear) t->linear--;
  if (!(t->regs[0] & 0x80)) t->linearReload = 0;
}
static void clockQuarter(void){
  clockEnvelope(&apu.pulse[0].env, apu.pulse[0].regs[0]);
  clockEnvelope(&apu.pulse[1].env, apu.pulse[1].regs[0]);
  clockEnvelope(&apu.noise.env, apu.noise.regs[0]);
  clockLinear();
}
static void clockHalf(void){ clockLength(); clockSweep(0); clockSweep(1); }
static void clockFrame(void){
  u32 f = ++apu.frameCycle;
  if (!apu.frameMode5){
    if (f == 7457 || f == 22371) clockQuarter();
    else if (f == 14913 || f == 29829){ clockQuarter(); clockHalf(); }
    else if (f == 29830) apu.frameCycle = 0;
  } else {
    if (f == 7457 || f == 22371) clockQuarter();
    else if (f == 14913 || f == 37281){ clockQuarter(); clockHalf(); }
    else if (f == 37282) apu.frameCycle = 0;
  }
}
static void dmcRestart(void){
  Dmc *d = &apu.dmc;
  d->addr = d->sampleAddr; d->bytes = d->sampleLen; d->bufferEmpty = 1; d->bits = 8; d->silence = 1;
}
static void dmcFetch(void){
  Dmc *d = &apu.dmc;
  if (!d->bufferEmpty || !d->bytes) return;
  d->buffer = dmcMemory[d->addr]; d->bufferEmpty = 0;
  d->addr++; if (d->addr > 0xffff) d->addr = 0x8000;
  if (!--d->bytes){
    if (d->regs[0] & 0x40) dmcRestart();
    else if (d->regs[0] & 0x80) d->irq = 1;
  }
}
static void clockDmc(void){
  Dmc *d = &apu.dmc;
  dmcFetch();
  if (d->timer){ d->timer--; return; }
  d->timer = d->period;
  if (!d->silence){
    if (d->shift & 1){ if (d->output < 126) d->output += 2; }
    else if (d->output > 1) d->output -= 2;
  }
  d->shift >>= 1;
  if (!--d->bits){
    d->bits = 8;
    if (d->bufferEmpty) d->silence = 1;
    else { d->silence = 0; d->shift = d->buffer; d->bufferEmpty = 1; }
  }
}

void apu_reset(void){
  memset(&apu, 0, sizeof(apu));
  apu.noise.lfsr = 1;
  apu.dmc.period = dmcPeriods[0]; apu.dmc.sampleAddr = 0xc000; apu.dmc.sampleLen = 1;
  apu.dmc.addr = 0xc000; apu.dmc.bits = 8; apu.dmc.bufferEmpty = 1; apu.dmc.silence = 1;
  memset(scope, 0, sizeof(scope));
}

void apu_write(u32 addr, u32 value){
  u8 data = (u8)value;
  u32 a = addr & 0xffff;
  if (a >= 0x4000 && a <= 0x4007){
    int index = a >= 0x4004 ? 1 : 0; Pulse *p = &apu.pulse[index]; u8 r = a & 3;
    p->regs[r] = data;
    if (r == 1) p->sweepReload = 1;
    else if (r == 2) updatePulsePeriod(p);
    else if (r == 3){ updatePulsePeriod(p); if (p->enabled) p->length = lengthTable[data >> 3]; p->seq = 0; p->env.start = 1; }
    return;
  }
  if (a >= 0x4008 && a <= 0x400b){
    Tri *t = &apu.tri; u8 r = a - 0x4008; t->regs[r] = data;
    if (r == 2) updateTriPeriod();
    else if (r == 3){ updateTriPeriod(); if (t->enabled) t->length = lengthTable[data >> 3]; t->linearReload = 1; }
    return;
  }
  if (a >= 0x400c && a <= 0x400f){
    Noise *n = &apu.noise; u8 r = a - 0x400c; n->regs[r] = data;
    if (r == 2) n->period = noisePeriods[data & 15];
    else if (r == 3){ if (n->enabled) n->length = lengthTable[data >> 3]; n->env.start = 1; }
    return;
  }
  if (a >= 0x4010 && a <= 0x4013){
    Dmc *d = &apu.dmc; u8 r = a - 0x4010; d->regs[r] = data;
    if (r == 0){ d->period = dmcPeriods[data & 15]; if (!(data & 0x80)) d->irq = 0; }
    else if (r == 1) d->output = data & 0x7f;
    else if (r == 2) d->sampleAddr = 0xc000 + ((u16)data << 6);
    else d->sampleLen = ((u16)data << 4) + 1;
    return;
  }
  if (a == 0x4015){
    Dmc *d = &apu.dmc;
    apu.pulse[0].enabled = (data & 1) != 0; apu.pulse[1].enabled = (data & 2) != 0;
    apu.tri.enabled = (data & 4) != 0; apu.noise.enabled = (data & 8) != 0; d->enabled = (data & 16) != 0;
    if (!(data & 1)) apu.pulse[0].length = 0;
    if (!(data & 2)) apu.pulse[1].length = 0;
    if (!(data & 4)) apu.tri.length = 0;
    if (!(data & 8)) apu.noise.length = 0;
    if (!(data & 16)){ d->bytes = 0; d->bufferEmpty = 1; d->silence = 1; d->bits = 8; }
    else if (!d->bytes) dmcRestart();
    d->irq = 0;
    return;
  }
  if (a == 0x4017){
    apu.frameMode5 = (data & 0x80) != 0; apu.frameIrqInhibit = (data & 0x40) != 0; apu.frameCycle = 0;
    if (apu.frameMode5){ clockQuarter(); clockHalf(); }
  }
}

void apu_clock(void){
  Tri *t = &apu.tri;
  clockFrame();
  if (t->timer) t->timer--;
  else { t->timer = t->period; if (t->length && t->linear && t->period > 1) t->seq = (t->seq + 1) & 31; }
  if (!(apu.cycles & 1)){
    int i;
    for (i = 0; i < 2; i++){
      Pulse *p = &apu.pulse[i];
      if (p->timer) p->timer--; else { p->timer = p->period; p->seq = (p->seq + 1) & 7; }
    }
    if (apu.noise.timer) apu.noise.timer--;
    else {
      u8 tap = (apu.noise.regs[2] & 0x80) ? 6 : 1;
      u8 feedback = (apu.noise.lfsr ^ (apu.noise.lfsr >> tap)) & 1;
      apu.noise.lfsr = (apu.noise.lfsr >> 1) | ((u16)feedback << 14);
    }
  }
  clockDmc(); apu.cycles++;
}

static u8 pulseOutput(int index){
  Pulse *p = &apu.pulse[index]; u8 duty = (p->regs[0] >> 6) & 3;
  if (!p->enabled || !p->length || pulseMuted(index) || !dutyTable[duty][p->seq]) return 0;
  return envelopeVolume(&p->env, p->regs[0]);
}
static f32 triOutput(void){
  Tri *t = &apu.tri;
  if (!t->enabled || !t->length || !t->linear) return 0;
  return t->period <= 1 ? 7.5f : triSeq[t->seq];
}
static u8 noiseOutput(void){
  Noise *n = &apu.noise;
  if (!n->enabled || !n->length || (n->lfsr & 1)) return 0;
  return envelopeVolume(&n->env, n->regs[0]);
}

f32 apu_output(void){
  u8 p1 = pulseOutput(0), p2 = pulseOutput(1), noise = noiseOutput();
  f32 tri = triOutput(), dmc = apu.dmc.output & 0x7f, pulseSum = p1 + p2;
  f32 pulseOut = pulseSum ? 95.88f / ((8128.0f / pulseSum) + 100.0f) : 0;
  f32 tndDen = tri / 8227.0f + noise / 12241.0f + dmc / 22638.0f;
  scope[0] = p1 / 15.0f; scope[1] = p2 / 15.0f; scope[2] = tri / 15.0f;
  scope[3] = noise / 15.0f; scope[4] = dmc / 127.0f;
  return pulseOut + (tndDen ? 159.79f / ((1.0f / tndDen) + 100.0f) : 0);
}

u32 apu_dmc_memory_ptr(void){ return (u32)(unsigned long)dmcMemory; }
u32 apu_scope_ptr(void){ return (u32)(unsigned long)scope; }
