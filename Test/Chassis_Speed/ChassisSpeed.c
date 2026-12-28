/** @file ChassisSpeed.c @brief 板1独立点动专项，电脑经 DAP 虚拟串口控制四轮转子速度。 */
#include "Board_Config.h"
#include "HeavyBoard.h"
#include "HeavyWheel.h"
#include "Mc02CanBus.h"
#include "Uart1_Buffer.h"
#include <math.h>
#include <stdio.h>

#if RM2027_BOARD_ROLE != RM2027_ROLE_LOWER || !UART1_RX_ENABLE
#error "Chassis speed test requires board 1 and USART1 RX"
#endif

#define REPORT_US       40000U   /*!< 发送一组诊断和新命令序号的周期，µs。 */
#define COMMAND_US      100000U  /*!< 电脑指令有效期，µs，到期重新锁定。 */
#define ARM_US          3000000U /*!< 解锁后等待点动的最长时间，µs。 */
#define STILL_US        300000U  /*!< 解锁前四轮连续静止时间，µs。 */
#define FRESH_US        30000U   /*!< 单轮帧龄允许的最大值，µs，超过时锁定。 */
#define SKEW_US         4000U    /*!< 解锁及等待起步时同组四轮允许的最大时间差，µs。 */
#define MAX_STEP_US     5000U    /*!< 板级轮询间隔上限，µs。 */
#define STALL_US        2000000U /*!< 连续高电流且低速的最长时间，µs。 */
#define STALL_RPM       5.0f     /*!< 堵转要求滤波转速绝对值低于此值，转子 rpm。 */
#define DERATE_TEMP_C   55U      /*!< 单轮达到此温度时该轮目标转速减半，℃。 */
#define MAX_TEMP_C      80U      /*!< 任一轮反馈温度达到此值停止点动，℃。 */
#define MAX_RPM         2150     /*!< 专项单帧转子超速停机门槛，rpm，低于参考普通模式约 2200 rpm 上限。 */
#define STILL_RPM       10       /*!< 解锁前静止判据，转子 rpm。 */
#define REVERSE_REF_RPM 60.0f    /*!< 方向检查的目标转子转速门槛，rpm。 */
#define REVERSE_HOLD_US 400000U  /*!< 目标明确后滤波转速持续反向的最长时间，µs。 */
#define REVERSE_RATIO   0.5f     /*!< 反向反馈幅值与目标幅值的比值门槛。 */
#define TARGET_BOUND_RPM 3000.0f /*!< 内部目标上限及编码器连续性估算上界，转子 rpm。 */
#define COUNTS_PER_REV  8192     /*!< 电机转子单圈编码器计数。 */
#define RIM_MAX_MPS     0.90f    /*!< 普通模式轮缘速度上限，m/s。 */
#define OVERCURRENT_US  100000U  /*!< 反馈过流持续时间上限，µs。 */
#define CURRENT_MARGIN  500.0f   /*!< 电调反馈过流门槛相对指令限幅的余量，raw。 */
#define DECEL_MPS2      1.0f     /*!< 松键时直行给定的减速度，m/s²。 */
#define BRAKE_LIMIT     750.0f   /*!< 松键后仅允许与实际转向相反的制动，raw。 */
#define BRAKE_US        1500000U /*!< 受控停车的最长时间，µs，到期强制清零。 */
#define SETTLE_US       150000U  /*!< 停车时四轮连续停稳时间，µs。 */
#define SETTLE_RPM      (0.05f * (3591.0f / 187.0f) * 9.549296586f) /*!< 轮轴 0.05 rad/s 对应的转子 rpm。 */
#define TARGET_MPS      0.850f   /*!< 接近参考轮缘上限的普通档点动速度目标，m/s，约 2078 转子 rpm。 */
#define ACCEL_MPS2      0.50f    /*!< 直行给定起步加速度，m/s²，约 1.70 s 到达目标。 */
#define STALL_RATIO     0.95f    /*!< 输出达到限流的此比例才累计低速时间。 */
#define RPM_ALPHA       0.15f    /*!< 每帧新转速在反馈低通中的权重。 */
#define DEAD_IN_RPM     2.0f     /*!< 目标和误差同时小于此绝对值进入死区，转子 rpm。 */
#define DEAD_OUT_RPM    3.0f     /*!< 误差绝对值大于此值退出死区，转子 rpm。 */
#define SPEED_KP        2.5f     /*!< 速度比例增益，raw/rpm。 */
#define SPEED_KI        4.0f     /*!< 速度积分增益，raw/(rpm·s)。 */
#define SPEED_KD        0.015f   /*!< 速度微分增益，raw·s/rpm。 */
#define D_FILTER_S      0.012f   /*!< 误差微分低通时间常数，s，4 ms 步长时权重为 0.25。 */
#define INTEGRAL_LIMIT  700.0f   /*!< 积分项绝对值上限，C620 电流指令原始码。 */
#define I_DECAY_PER_S   10.0f    /*!< 误差与积分反向时的额外积分衰减率，1/s。 */
#define FF_RAW          450.0f   /*!< 克服静摩擦的满额前馈，raw。 */
#define FF_START_RPM    5.0f     /*!< 目标绝对值超过此值开始增加前馈，转子 rpm。 */
#define FF_FULL_RPM     15.0f    /*!< 达到满额前馈的目标绝对值，也是起步助力门槛，转子 rpm。 */
#define FF_FADE_RPM     10.0f    /*!< 沿目标方向超速超过此值开始撤前馈，转子 rpm。 */
#define FF_OFF_RPM      40.0f    /*!< 沿目标方向超速达到此值撤完前馈，转子 rpm。 */
#define BOOST_RAW       350.0f   /*!< 起步时额外补偿的最大电流指令，raw。 */
#define BOOST_END_RPM   30.0f    /*!< 实测转速绝对值达到此值撤完助力，转子 rpm。 */
#define BOOST_ERROR_RPM 20.0f    /*!< 沿目标方向的欠速必须超过此值才助力，转子 rpm。 */
#define SLEW_RAW_PER_S  (300.0f / 0.004f) /*!< 按汇总每 4 ms 变化 300 raw，折算为 raw/s。 */
#define CURRENT_LIMIT   7500.0f  /*!< 每轮电流指令上限，raw，约 9.16 A，低于 M3508 10 A 标称电流并随功率比例缩放。 */
#define VIRTUAL_POWER_W 24.0f    /*!< 本专项仅供虚拟功率调试，固定占位值，W，无实测功率输入。 */
#define WORK_POWER_W    40.0f    /*!< 参考行走工作功率，W。 */
#define HARD_POWER_W    50.0f    /*!< 虚拟输入达到此值禁止驱动，W。 */
#define STOP_FRAMES     3U       /*!< 退出后需要确认发送成功的零电流帧数。 */
#define COMMAND_SIZE    8U       /*!< 帧头、操作、四字节报告序号和两字节校验的总长度。 */

/** @brief 单轮点动期间保存的 PID 和限斜率状态，锁定时整组复位。 */
typedef struct
{
  float integral;           /*!< 积分贡献，raw。 */
  float previousError;      /*!< 上次转子速度误差，rpm。 */
  float derivative;         /*!< 滤波后的误差变化率，rpm/s。 */
  float output;             /*!< 限斜率后、整数量化前的电流指令，raw。 */
  bool haveError;           /*!< 已有相邻误差可用于差分。 */
  bool dead;                /*!< 处于小目标、小误差死区。 */
} SpeedLoop;


/** @brief 每个轮位各自保留反馈、速度环和低速计时。 */
typedef struct
{
  Mc02C620Feedback sample;  /*!< 仅接受对应 ID 的最近反馈。 */
  uint16_t lastAngle;       /*!< 同轮上次有效的转子单圈编码器计数。 */
  uint64_t stamp;           /*!< 中断取帧时间，µs。 */
  uint64_t slowSince;       /*!< 连续低速起点，µs，零表示未计时。 */
  uint64_t reverseSince;    /*!< 连续滤波反向的首帧时标，µs，零表示未计时。 */
  uint64_t overSince;       /*!< 连续反馈过流首帧时标，µs。 */
  float filtered;           /*!< 每次收到有效 CAN 帧后更新的转子转速，rpm。 */
  SpeedLoop loop;           /*!< 当前轮独立的控制历史。 */
  bool seen;                /*!< 上电以来收到过有效反馈。 */
} SpeedWheel;

/** @brief 锁定时保留第一个触发保护的轮位，后续反馈与停止帧不覆盖。 */
typedef struct
{
  unsigned id;             /*!< CAN1 电机 ID 1 至 4，零表示本次没有单轮故障。 */
  float target;            /*!< 触发时的目标转子 rpm。 */
  int16_t previousCmd;     /*!< 该轮最近算出的电流指令 raw，不保证已送达电调。 */
  Mc02C620Feedback sample; /*!< 触发保护时使用的电调反馈。 */
} WheelFault;


/** @brief 板级任务独占的点动状态，所有时间均来自 CAN 驱动的 DWT 微秒时基。 */
typedef struct
{
  SpeedWheel wheel[WHEEL_COUNT];
  WheelFault fault;                /*!< 仅在下一次成功解锁时清空。 */
  bool lateral, rotating;          /*!< 当前运动是否包含横移或旋转，减速时沿用。 */
  int8_t forwardSign, leftSign, yawSign; /*!< 前后、左右和偏航方向分量，取 -1、0、+1，减速时保留。 */
  float rampMps;                   /*!< 当前平移斜坡给定，m/s，松键时从该值降至零。 */
  float target[WHEEL_COUNT];       /*!< 右前、左前、左后、右后目标转子 rpm。 */
  int16_t current[WHEEL_COUNT];    /*!< 准备发送的四路电流原始码。 */
  Mc02CanTxRequest tx;             /*!< 请求对象持续有效直到驱动回写。 */
  bool waiting, nonzero;           /*!< 有待核对的发送结果，及该次是否含运动指令。 */
  bool zeroConfirmed;              /*!< 本次解锁后，已确认至少一帧零电流发送完成。 */
  unsigned zeros;                  /*!< 停止后尚需确认的零帧数。 */
  uint64_t lastStep, lastReport;    /*!< 上次控制和串口报告时刻，µs。 */
  uint64_t lastCommand;             /*!< 最近有效回包的处理时刻，µs。 */
  uint64_t stillSince, start;       /*!< 静止计时起点和当前状态进入时刻，µs。 */
  uint32_t token, replies;         /*!< 本次报告序号、累计校验通过的电脑回包数。 */
  uint8_t packet[COMMAND_SIZE];       /*!< 当前 USART1 命令帧的 8 字节拼接区。 */
  unsigned used, fresh;            /*!< 待拼字节数、ID1 至 ID4 的新鲜位图。 */
  bool initialized, available;     /*!< 板级初始化成功、本次序号尚未使用。 */
  char state;                      /*!< L 锁定、A 已解锁、单字母单轴、1–8 平移加旋转、D 减速。 */
  const char *reason;              /*!< 最近一次锁定原因，保留至下次解锁。 */
} SpeedTest;

static SpeedTest test;                  /*!< 由 defaultTask 独占更新的板1点动状态。 */


/** @brief 判断状态或操作码是否为单轴或平移加旋转的组合运动。 */
static bool IsTranslation(char op)
{
  return op == 'F' || op == 'B' || op == 'J' || op == 'K' || op == 'Q' || op == 'E' ||
         (op >= '1' && op <= '8');
}

/** @brief 将方向操作码解码为前后、左右、偏航符号并返回活动轴数。 */
static uint8_t MotionAxes(char op, int8_t *forward, int8_t *left, int8_t *yaw)
{
  *forward = 0; *left = 0; *yaw = 0;
  switch (op)
  {
    case 'F': *forward = 1; break;
    case 'B': *forward = -1; break;
    case 'J': *left = 1; break;
    case 'K': *left = -1; break;
    case 'Q': *yaw = 1; break;
    case 'E': *yaw = -1; break;
    case '1': *forward = 1; *yaw = 1; break;
    case '2': *forward = 1; *yaw = -1; break;
    case '3': *forward = -1; *yaw = 1; break;
    case '4': *forward = -1; *yaw = -1; break;
    case '5': *left = 1; *yaw = 1; break;
    case '6': *left = 1; *yaw = -1; break;
    case '7': *left = -1; *yaw = 1; break;
    case '8': *left = -1; *yaw = -1; break;
    default: return 0U;
  }
  return (uint8_t)((*forward != 0) + (*left != 0) + (*yaw != 0));
}

/** @brief 只允许增减旋转分量，平移轴切换或同轴反向必须先松键停车。 */
static bool MotionCompatible(char from, char to)
{
  int8_t fromForward, fromLeft, fromYaw, toForward, toLeft, toYaw;
  if (!MotionAxes(from, &fromForward, &fromLeft, &fromYaw) ||
      !MotionAxes(to, &toForward, &toLeft, &toYaw)) return false;
  if ((fromForward && toForward && fromForward != toForward) ||
      (fromLeft && toLeft && fromLeft != toLeft) ||
      (fromYaw && toYaw && fromYaw != toYaw)) return false;
  if ((fromForward && toLeft) || (fromLeft && toForward)) return false;
  return true;
}


/** @brief 退出运动时清除四轮控制历史，撤销尚在等待的运动帧，随后补发零电流。 */
static void Stop(SpeedTest *s, const char *reason)
{
  s->available = false;
  if (s->state == 'L') return;
  s->state = 'L';
  s->reason = reason;
  s->stillSince = 0U;
  s->zeros = STOP_FRAMES;
  s->rampMps = 0.0f;
  if (s->tx.Pending && s->nonzero) Mc02Can_Abort(&s->tx);
  for (unsigned i = 0; i < WHEEL_COUNT; ++i)
  {
    s->wheel[i].loop = (SpeedLoop){0};
    s->wheel[i].slowSince = 0U;
    s->wheel[i].reverseSince = 0U;
    s->wheel[i].overSince = 0U;
    s->target[i] = 0.0f;
    s->current[i] = 0;
  }
}


/**
 * @brief 在清零前复制触发轮的数据，随即走原有停机路径，串口格式化留到报告周期。
 * @param[in,out] s 板级任务持有的点动状态。
 * @param[in] index 触发轮下标，0 至 3。
 * @param[in] reason 锁定原因，指向常量字符串。
 */
static void StopWheel(SpeedTest *s, unsigned index, const char *reason)
{
  if (s->state != 'L')
  {
    s->fault = (WheelFault){.id = index + 1U, .target = s->target[index],
                            .previousCmd = s->current[index], .sample = s->wheel[index].sample};
  }
  Stop(s, reason);
}


/**
 * @brief 按汇总的虚拟功率计算速度和电流公用比例。无效输入或硬限返回零。
 * @param[in] watts 调试功率，W。此专项未接功率计，不能验证真实功率。
 */
static float WalkScale(float watts)
{
  if (!isfinite(watts) || watts < 0.0f || watts >= HARD_POWER_W) return 0.0f;
  return watts <= WORK_POWER_W ? 1.0f : WORK_POWER_W / watts;
}


/**
 * @brief 按 CAN 时标确认滤波转速连续反向且幅值超过目标的 50%。
 * @param[in,out] w 当前轮的反馈和反向计时，同一帧重复检查不延长计时。
 * @param[in] ref 带安装方向的目标转子转速，rpm。
 * @return 反向达到停机条件时返回 true。
 */
static bool ReverseTrip(SpeedWheel *w, float ref)
{
  if (fabsf(ref) <= REVERSE_REF_RPM || w->filtered * ref >= -REVERSE_RATIO * ref * ref)
  {
    w->reverseSince = 0U;
    return false;
  }
  if (!w->reverseSince) w->reverseSince = w->stamp;
  return w->stamp - w->reverseSince >= REVERSE_HOLD_US;
}


/**
 * @brief 检查相邻两帧编码器最短计数差。沿用归档 mh_core 的 1 ms 和 32 计数余量。
 * @param[in] w 已保存上帧计数和本帧样本的轮位。
 * @param[in] interval 同轮两帧的接收时间差，µs，已排除超时。
 * @return 同时标、正好半圈或超出变化上界时返回 false。
 */
static bool AngleContinuous(const SpeedWheel *w, uint64_t interval)
{
  int delta = (int)w->sample.angle_raw - (int)w->lastAngle;
  if (delta > COUNTS_PER_REV / 2) delta -= COUNTS_PER_REV;
  if (delta < -COUNTS_PER_REV / 2) delta += COUNTS_PER_REV;
  const float bound = ((float)interval * 1e-6f + 0.001f) * TARGET_BOUND_RPM * (COUNTS_PER_REV / 60.0f) + 32.0f;
  return interval > 0U && fabsf((float)delta) < COUNTS_PER_REV / 2 && fabsf((float)delta) <= bound;
}


/**
 * @brief 每帧解码成功后检查原始反馈，按帧更新速度低通，异常时立即锁定。
 * @param[in,out] s 已写入本帧 sample 的点动状态。
 * @param[in] index 反馈轮位下标，0 至 3。
 * @param[in] stamp 本帧的 CAN 接收时标，µs，已排除倒序。
 */
static void UpdateFeedback(SpeedTest *s, unsigned index, uint64_t stamp)
{
  SpeedWheel *w = &s->wheel[index];
  /* 首帧和断流后重新起算，重复轮询同一帧不改变滤波结果。 */
  const uint64_t interval = stamp - w->stamp;
  const bool gap = w->seen && interval > FRESH_US;
  const bool restart = !w->seen || gap;
  w->stamp = stamp;
  if (w->sample.angle_raw >= COUNTS_PER_REV || (!restart && !AngleContinuous(w, interval)))
  {
    w->seen = false;
    s->stillSince = 0U;
    StopWheel(s, index, "continuity");
    return;
  }
  if (w->sample.temp_c >= MAX_TEMP_C ||
      w->sample.rpm >= MAX_RPM || w->sample.rpm <= -MAX_RPM)
  {
    w->seen = false;
    s->stillSince = 0U;
    StopWheel(s, index, "wheel_limit");
    return;
  }
  w->lastAngle = w->sample.angle_raw;
  w->seen = true;
  if (restart) w->filtered = w->sample.rpm;
  else w->filtered += RPM_ALPHA * ((float)w->sample.rpm - w->filtered);

  /* 一轮可能取到多帧，不能让后续正常帧掩盖反转，也不能跨断流累计。 */
  if (restart) w->reverseSince = w->overSince = 0U;
  /* 任务先收帧再检查年龄，避免刚到的反馈掩盖两次轮询之间的断流。 */
  if (gap)
  {
    s->stillSince = 0U;
    if (s->state != 'L') Stop(s, "feedback");
  }
  if (s->state == 'L' || stamp < s->start) return;
  const float limit = s->state == 'D' ? BRAKE_LIMIT : CURRENT_LIMIT * WalkScale(VIRTUAL_POWER_W);
  if (fabsf((float)w->sample.current_raw) > limit + CURRENT_MARGIN)
  {
    if (!w->overSince) w->overSince = stamp;
    if (stamp - w->overSince >= OVERCURRENT_US) { StopWheel(s, index, "overcurrent"); return; }
  }
  else w->overSince = 0U;
  if ((IsTranslation(s->state)) && ReverseTrip(w, s->target[index]))
    StopWheel(s, index, "reverse");
}


/** @brief 从 CAN1 取一批反馈，错误角度、过温和超速即使只出现一帧也中断点动。 */
static void ReadWheels(SpeedTest *s)
{
  Mc02CanFrame frame;
  for (unsigned n = 0; n < MC02_CAN_RXQ_SIZE; ++n)
  {
    if (!Mc02Can_TakeRxBus(MC02_CAN_BUS1, &frame)) break;
    const unsigned index = frame.id - MC02_CAN1_FB_FIRST_ID;
    if (index >= WHEEL_COUNT || frame.dlc != 8U) continue;
    SpeedWheel *w = &s->wheel[index];
    if (frame.rx_us < w->stamp || !Mc02Can_DecodeC620(frame.id, frame.data, &w->sample)) continue;
    UpdateFeedback(s, index, frame.rx_us);
  }
}


/** @brief 判定四轮同步、总线状态和任务间隔，只有连续静止且停机零帧已发完才允许解锁。 */
static bool Ready(SpeedTest *s, uint64_t now)
{
  uint64_t oldest = UINT64_MAX, newest = 0U;
  bool still = true;
  s->fresh = 0U;
  for (unsigned i = 0; i < WHEEL_COUNT; ++i)
  {
    const SpeedWheel *w = &s->wheel[i];
    if (w->seen && now - w->stamp <= FRESH_US) s->fresh |= 1U << i;
    if (w->stamp < oldest) oldest = w->stamp;
    if (w->stamp > newest) newest = w->stamp;
    if (w->sample.rpm > STILL_RPM || w->sample.rpm < -STILL_RPM) still = false;
  }

  const char *fault = NULL;
  if (now - s->lastStep > MAX_STEP_US) fault = "timing";
  else if (g_mc02_can_stats.bus_off[0] || g_mc02_can_stats.error_passive_active[0] ||
           g_mc02_can_stats.error_warning_active[0]) fault = "can";
  else if (s->fresh != 15U ||
           ((s->state == 'L' || s->state == 'A') && newest - oldest > SKEW_US)) fault = "feedback";
  else if (WalkScale(VIRTUAL_POWER_W) <= 0.0f) fault = "power";
  else if (s->state == 'A' && !still) fault = "moving";
  else if (s->state != 'L' && now - s->lastCommand >= COMMAND_US) fault = "timeout";
  else if (s->state == 'D' && now - s->start >= BRAKE_US) fault = "brake_limit";
  else if (s->state == 'A' && now - s->start >= ARM_US) fault = "limit";

  if (fault && s->state != 'L') Stop(s, fault);
  if (s->state == 'D') return false; /* 停车使用独立的滤波停稳判据，由 Calculate 更新计时。 */
  if (!still || s->state != 'L' || s->zeros || fault)
  {
    s->stillSince = 0U;
    return false;
  }
  if (!s->stillSince) s->stillSince = now;
  return now - s->stillSince >= STILL_US;
}


/** @brief 对帧头至序号的六字节计算 CRC16，初值 0xFFFF，高位先行。 */
static uint16_t CommandCRC(const uint8_t *data)
{
  uint16_t crc = 0xFFFFU;
  for (unsigned i = 0; i < COMMAND_SIZE - 2U; ++i)
  {
    crc ^= (uint16_t)data[i] << 8;
    for (unsigned bit = 0; bit < 8U; ++bit)
      crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000U) ? 0x1021U : 0U));
  }
  return crc;
}


/** @brief 只接受本轮报告的一次回包。停止命令无需匹配序号，运行中禁止直接反向。 */
static void Command(SpeedTest *s, uint64_t now, bool ready)
{
  const uint8_t *p = s->packet;
  const uint32_t id = ((uint32_t)p[2] << 24) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 8) | p[5];
  const char op = (char)p[1];
  if (CommandCRC(p) != (uint16_t)((p[6] << 8) | p[7])) { Stop(s, "crc"); return; }
  if (op == 'X') { s->available = false; Stop(s, "stop"); return; }
  /* 松键立即退出驱动。松键帧不刷新通信超时，减速期间仍需有效的 H 回包。 */
  if (op == 'R')
  {
    s->available = false;
    if (!IsTranslation(s->state)) { Stop(s, "stop"); return; }
    if (s->tx.Pending && s->nonzero) Mc02Can_Abort(&s->tx);
    s->state = 'D';
    s->start = now;
    s->stillSince = 0U;
    for (unsigned i = 0; i < WHEEL_COUNT; ++i) s->wheel[i].loop = (SpeedLoop){0};
    return;
  }
  if (!s->available || id != s->token || now - s->lastReport >= REPORT_US)
  {
    Stop(s, "sequence");
    return;
  }
  s->available = false;
  ++s->replies;
  s->lastCommand = now;

  if (op == 'P') { Stop(s, "stop"); return; }
  if (s->state == 'L')
  {
    if (op == 'V' && ready && WalkScale(VIRTUAL_POWER_W) > 0.0f)
    {
      s->state = 'A';
      s->zeroConfirmed = false;
      s->start = now;
      s->reason = "none";
      s->fault = (WheelFault){0};
    }
    return;
  }
  if ((s->state == 'A' || s->state == 'D') && op == 'H') return;
  if (IsTranslation(op) && ((s->state == 'A' && s->zeroConfirmed) ||
      (IsTranslation(s->state) && MotionCompatible(s->state, op))))
  {
    if (s->state == 'A') s->start = now;
    s->state = op;
    return;
  }
  Stop(s, "command");
}


/** @brief 每轮最多处理一环字节，按固定长度拼包，丢字节或意外数据均停止输出。 */
static void ReadCommands(SpeedTest *s, uint64_t now, bool ready)
{
  for (unsigned n = 0; n < 64U; ++n)
  {
    const int byte = Uart1Buffer_ReadByte();
    if (byte == -1) break;
    if (byte < 0 || (!s->used && byte != 0xA5))
    {
      s->used = 0U;
      Stop(s, "uart");
      continue;
    }
    s->packet[s->used++] = (uint8_t)byte;
    if (s->used == COMMAND_SIZE)
    {
      s->used = 0U;
      Command(s, now, ready);
    }
  }
}


/** @brief 将渐入或撤除比例限制在 0 到 1，越界时采用相应端点。 */
static float UnitRatio(float value)
{
  return fminf(1.0f, fmaxf(0.0f, value));
}


/**
 * @brief 按目标方向计算前馈与起步助力，返回带符号的 C620 电流指令 raw。
 * @param[in] ref 已包含电机安装符号的目标转子 rpm。
 * @param[in] rpm 滤波后的实际转子 rpm。
 */
static float FeedForward(float ref, float rpm)
{
  const float target = fabsf(ref);
  const float lag = copysignf(1.0f, ref) * (ref - rpm);
  const float rise = UnitRatio((target - FF_START_RPM) / (FF_FULL_RPM - FF_START_RPM));
  const float retain = UnitRatio((FF_OFF_RPM + lag) / (FF_OFF_RPM - FF_FADE_RPM));
  float raw = FF_RAW * rise * retain;
  if (target > FF_FULL_RPM && lag > BOOST_ERROR_RPM && fabsf(rpm) < BOOST_END_RPM)
    raw += BOOST_RAW * (1.0f - fabsf(rpm) / BOOST_END_RPM);
  return copysignf(raw, ref);
}


/**
 * @brief 单轮速度 PID，输出经过幅值和变化率限制的电流指令 raw。
 * @param[in,out] loop 本轮独有的积分、微分、死区及输出状态。
 * @param[in] ref 目标转子 rpm，方向与电调反馈一致。
 * @param[in] rpm 低通后的转子 rpm。
 * @param[in] dt 本次控制间隔，s，任务已检查上限。
 * @param[in] limit 本拍允许的电流指令绝对值，raw。
 */
static int16_t SpeedCurrent(SpeedLoop *loop, float ref, float rpm, float dt, float limit)
{
  const float error = ref - rpm;
  if (loop->dead) loop->dead = fabsf(error) <= DEAD_OUT_RPM;
  else loop->dead = fabsf(ref) < DEAD_IN_RPM && fabsf(error) < DEAD_IN_RPM;

  float request = 0.0f;
  if (loop->dead)
  {
    loop->integral = 0.0f;
    loop->derivative = 0.0f;
    loop->haveError = false;
  }
  else
  {
    /* 直接计算低通后的差分，避免相同时间戳导致除零。 */
    if (loop->haveError && dt > 0.0f)
      loop->derivative += (error - loop->previousError - dt * loop->derivative) / (D_FILTER_S + dt);
    loop->previousError = error;
    loop->haveError = true;

    const float base = SPEED_KP * error + SPEED_KD * loop->derivative + FeedForward(ref, rpm);
    if (loop->integral * error < 0.0f) loop->integral *= 1.0f - I_DECAY_PER_S * dt;
    const float next = fmaxf(-INTEGRAL_LIMIT, fminf(INTEGRAL_LIMIT, loop->integral + SPEED_KI * error * dt));
    /* 已到总幅值边界时，只放行能够解除饱和的积分。 */
    if (fabsf(base + next) <= limit || (base + next) * error < 0.0f)
      loop->integral = next;
    request = fmaxf(-limit, fminf(limit, base + loop->integral));
  }

  const float step = SLEW_RAW_PER_S * dt;
  loop->output += fmaxf(-step, fminf(step, request - loop->output));
  loop->output = fmaxf(-limit, fminf(limit, loop->output));
  return (int16_t)lroundf(loop->output);
}


/**
 * @brief 按本拍限斜率后的输出与同轮滤波速度累计高电流堵转时间。
 * @param[in,out] s 板级任务持有的点动状态，故障时保存快照并清零。
 * @param[in] index 轮位下标，0 至 3。
 * @param[in] limit 已按功率缩放的驱动电流上限，raw。
 * @param[in] now 本次控制时刻，µs。
 * @return 该轮已触发停机时返回 true。
 */
static bool StallTrip(SpeedTest *s, unsigned index, float limit, uint64_t now)
{
  SpeedWheel *w = &s->wheel[index];
  if (fabsf((float)s->current[index]) < STALL_RATIO * limit || fabsf(w->filtered) >= STALL_RPM)
  {
    w->slowSince = 0U;
    return false;
  }
  if (!w->slowSince) w->slowSince = now;
  if (now - w->slowSince < STALL_US) return false;
  StopWheel(s, index, "stall");
  return true;
}


/** @brief 按点动经过时间生成直行斜坡。松键后仅允许反向制动，停稳或超时清零。 */
static void Calculate(SpeedTest *s, uint64_t now)
{
  const float scale = WalkScale(VIRTUAL_POWER_W);
  if (scale <= 0.0f) { Stop(s, "power"); return; }
  const float dt = (float)(now - s->lastStep) * 1e-6f;
  const bool braking = s->state == 'D';
  const float maxMps = fminf(TARGET_MPS * scale, RIM_MAX_MPS);
  const float limit = braking ? BRAKE_LIMIT : CURRENT_LIMIT * scale;
  if (braking)
    s->rampMps = copysignf(fmaxf(0.0f, fabsf(s->rampMps) - DECEL_MPS2 * dt), s->rampMps);
  else
  {
    const float mps = fminf(maxMps, ACCEL_MPS2 * ((float)(now - s->start) * 1e-6f));
    const uint8_t activeAxes = MotionAxes(s->state, &s->forwardSign, &s->leftSign, &s->yawSign);
    if (!activeAxes) { Stop(s, "command"); return; }
    s->lateral = s->leftSign != 0;
    s->rotating = s->yawSign != 0;
    s->rampMps = mps;
  }
  const float turnRadius = 0.5f * (HeavyWheel_Geometry.WheelbaseM + HeavyWheel_Geometry.TrackWidthM);
  const uint8_t activeAxes = (uint8_t)((s->forwardSign != 0) + (s->leftSign != 0) + (s->yawSign != 0));
  const float axisMps = s->rampMps / (activeAxes ? activeAxes : 1U);
  const ChassisVelocity_TypeDef speed = {
    .ForwardMps = (float)s->forwardSign * axisMps,
    .LeftMps = (float)s->leftSign * axisMps,
    .YawRadps = (float)s->yawSign * axisMps / turnRadius
  };
  if (!HeavyWheel_InverseRPM(&speed, s->target)) { Stop(s, "kinematics"); return; }

  bool settled = s->rampMps == 0.0f;
  for (unsigned i = 0; i < WHEEL_COUNT; ++i)
  {
    SpeedWheel *w = &s->wheel[i];
    s->target[i] = fmaxf(-TARGET_BOUND_RPM, fminf(TARGET_BOUND_RPM, s->target[i]));
    if (w->sample.temp_c >= DERATE_TEMP_C) s->target[i] *= 0.5f;
    const float ref = s->target[i];
    if (braking)
    {
      if (fabsf(w->filtered) >= SETTLE_RPM) settled = false;
      /* 仅在实测超出减速给定时施加制动，不追赶给定，不带着积分越过零速。 */
      if (fabsf(w->filtered) < SETTLE_RPM || fabsf(w->filtered) <= fabsf(ref) ||
          w->filtered * w->sample.rpm <= 0.0f)
      {
        w->loop = (SpeedLoop){0};
        s->current[i] = 0;
        continue;
      }
      const float brakeRef = copysignf(fabsf(ref), w->filtered);
      s->current[i] = SpeedCurrent(&w->loop, brakeRef, w->filtered, dt, limit);
      if ((float)s->current[i] * w->sample.rpm >= 0.0f)
      {
        w->loop = (SpeedLoop){0};
        s->current[i] = 0;
      }
      continue;
    }
    if (ReverseTrip(w, ref)) { StopWheel(s, i, "reverse"); return; }
    s->current[i] = SpeedCurrent(&w->loop, ref, w->filtered, dt, limit);
    if (StallTrip(s, i, limit, now)) return;
  }
  if (!braking || !settled) s->stillSince = 0U;
  else if (!s->stillSince) s->stillSince = now;
  else if (now - s->stillSince >= SETTLE_US) Stop(s, "stop");
}


/** @brief 核对上一帧发送结果，失败撤销使能，停机零帧只按成功事件计数。 */
static void CheckTx(SpeedTest *s)
{
  if (!s->waiting || s->tx.Pending) return;
  s->waiting = false;
  if (s->tx.Flags != FDCAN_TX_EVENT) Stop(s, "tx");
  else if (!s->nonzero)
  {
    if (s->state == 'A') s->zeroConfirmed = true;
    if (s->zeros) --s->zeros;
  }
}


/** @brief 只向板1 CAN1 提交四轮组帧。上电锁定且没有点动过时不发送。 */
static void SendWheels(SpeedTest *s)
{
  if (s->waiting || (s->state == 'L' && !s->zeros)) return;
  uint8_t data[8];
  Mc02Can_EncodeC620Group(s->current, data);
  if (Mc02Can_SendRequest(MC02_CAN_BUS1, MC02_CAN1_GROUP_1_4_ID, 8U, data, &s->tx) != HAL_OK)
  {
    Stop(s, "submit");
    return;
  }
  s->waiting = true;
  s->nonzero = IsTranslation(s->state) || s->state == 'D';
}


/** @brief 每 40 ms 整行提交一次报告，实时反馈和上次单轮停机快照分开传输。 */
static void Report(SpeedTest *s, uint64_t now, bool ready)
{
  char line[256];
  const WheelFault *fault = &s->fault;
  s->lastReport = now;
  s->token = (uint32_t)now;
  s->available = false;
  int n = snprintf(line, sizeof line, "SPEED5,%lu,%lu,%c,%s,%u,%u,%u",
      (unsigned long)s->token, (unsigned long)s->replies, s->state, s->reason,
      (unsigned)(ready && s->state == 'L'), s->fresh, s->zeros);
  if (n < 0 || (size_t)n >= sizeof line) return;
  size_t used = (size_t)n;
  for (unsigned i = 0; i < WHEEL_COUNT; ++i)
  {
    const Mc02C620Feedback *w = &s->wheel[i].sample;
    n = snprintf(line + used, sizeof line - used, ",%d,%d,%d,%d,%u",
        (int)lroundf(s->target[i]), (int)w->rpm, (int)s->current[i],
        (int)w->current_raw, (unsigned)w->temp_c);
    if (n < 0 || (size_t)n >= sizeof line - used) return;
    used += (size_t)n;
  }
  n = snprintf(line + used, sizeof line - used, ",%u,%d,%d,%d,%d,%u",
      fault->id, (int)lroundf(fault->target), (int)fault->sample.rpm, (int)fault->previousCmd,
      (int)fault->sample.current_raw, (unsigned)fault->sample.temp_c);
  if (n < 0 || (size_t)n >= sizeof line - used) return;

  /* 旧日志中 64 字节整行后回包计数停滞。计入 CRLF，整倍数时补一个尾随空格。 */
  const bool pad = (used + (size_t)n + 2U) % 64U == 0U;
  Uart1Buffer_Printf("%s%s\r\n", line, pad ? " " : "");
  s->available = true;
}


/** @brief 生成的 main 传入三路句柄后绑定公共驱动，上电锁定，不启动遥控、IMU、加热或板间服务。 */
HAL_StatusTypeDef HeavyBoard_Init(FDCAN_HandleTypeDef *can1, FDCAN_HandleTypeDef *can2,
                                  FDCAN_HandleTypeDef *can3)
{
  if (test.initialized || Mc02Can_Init(can1, can2, can3) != HAL_OK) return HAL_ERROR;
  Uart1Buffer_Init();
  test = (SpeedTest){.initialized = true, .state = 'L', .reason = "boot"};
  return HAL_OK;
}


/** @brief defaultTask 每轮先取反馈并检查上一笔发送，再处理电脑命令、计算速度环和提交输出。 */
void HeavyBoard_Poll(void)
{
  SpeedTest *s = &test;
  if (!s->initialized) return;
  Mc02Can_Poll();
  ReadWheels(s);
  const uint64_t now = Mc02Can_TimeUs64();
  CheckTx(s);
  const bool ready = Ready(s, now);
  ReadCommands(s, now, ready);
  if (IsTranslation(s->state) || s->state == 'D') Calculate(s, now);
  SendWheels(s);
  s->lastStep = now;
  if (now - s->lastReport >= REPORT_US) Report(s, now, ready);
  Uart1Buffer_Poll();
}
