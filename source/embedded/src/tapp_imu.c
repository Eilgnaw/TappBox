#include "tapp_embedded.h"
#include "tal_api.h"
#include "tkl_i2c.h"

#include <math.h>
#include <string.h>

/* QMI8658 6-axis IMU on Waveshare T5AI Touch AMOLED 1.75" (shared I2C0) */
#define IMU_I2C_PORT      TUYA_I2C_NUM_0
#define QMI8658_WHO_AM_I  0x00
#define QMI8658_CTRL1     0x02
#define QMI8658_CTRL2     0x03
#define QMI8658_CTRL3     0x04
#define QMI8658_CTRL5     0x06
#define QMI8658_CTRL7     0x08
#define QMI8658_TEMP_L    0x33
#define QMI8658_AX_L      0x35

static bool    g_imu_ready = false;
static uint8_t g_imu_addr  = 0x6B;

static OPERATE_RET imu_write_reg(uint8_t addr, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return tkl_i2c_master_send(IMU_I2C_PORT, addr, buf, 2, FALSE);
}

static OPERATE_RET imu_read_regs(uint8_t addr, uint8_t reg, uint8_t *out, uint32_t len)
{
    OPERATE_RET rt = tkl_i2c_master_send(IMU_I2C_PORT, addr, &reg, 1, TRUE);
    if (rt != OPRT_OK) return rt;
    return tkl_i2c_master_receive(IMU_I2C_PORT, addr, out, len, FALSE);
}

bool tapp_imu_init(void)
{
    if (g_imu_ready) return true;

    /* I2C0 is already initialized by CST92xx touch driver (SCL=20, SDA=21).
     * Probe both 0x6B (SA0=1) and 0x6A (SA0=0). */
    const uint8_t addrs[2] = { 0x6B, 0x6A };
    uint8_t who = 0;

    for (int i = 0; i < 2; i++) {
        who = 0;
        if (imu_read_regs(addrs[i], QMI8658_WHO_AM_I, &who, 1) == OPRT_OK && who == 0x05) {
            g_imu_addr = addrs[i];
            break;
        }
    }
    if (who != 0x05) {
        PR_WARN("[TappIMU] QMI8658 not detected on I2C0 (who=0x%02x)", who);
        return false;
    }

    /* CTRL1: address auto-increment (bit6=1), little-endian */
    imu_write_reg(g_imu_addr, QMI8658_CTRL1, 0x40);
    /* CTRL2: Accel +/-4g (0x10) | ODR 125Hz (0x06) => 0x16 (LSB = 1/8192 g) */
    imu_write_reg(g_imu_addr, QMI8658_CTRL2, 0x16);
    /* CTRL3: Gyro +/-512 dps (0x50) | ODR 125Hz (0x06) => 0x56 (LSB = 1/64 dps) */
    imu_write_reg(g_imu_addr, QMI8658_CTRL3, 0x56);
    /* CTRL5: Enable accel & gyro LPF */
    imu_write_reg(g_imu_addr, QMI8658_CTRL5, 0x11);
    /* CTRL7: Enable Accel (bit0) + Gyro (bit1) */
    imu_write_reg(g_imu_addr, QMI8658_CTRL7, 0x03);

    g_imu_ready = true;
    PR_NOTICE("[TappIMU] QMI8658 initialized at I2C0 addr 0x%02x", g_imu_addr);
    return true;
}

bool tapp_imu_is_ready(void) { return g_imu_ready; }

void tapp_imu_set_sleep(bool sleep)
{
    if (!g_imu_ready) return;
    /* CTRL7 = 0x00 disables Accel + Gyro (low-power standby); 0x03 re-enables both */
    imu_write_reg(g_imu_addr, QMI8658_CTRL7, sleep ? 0x00 : 0x03);
}

bool tapp_imu_read(tapp_imu_data_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!g_imu_ready) return false;

    uint8_t raw[14] = {0};
    if (imu_read_regs(g_imu_addr, QMI8658_TEMP_L, raw, 14) != OPRT_OK) {
        return false;
    }

    int16_t raw_t  = (int16_t)((uint16_t)raw[0]  | ((uint16_t)raw[1]  << 8));
    int16_t raw_ax = (int16_t)((uint16_t)raw[2]  | ((uint16_t)raw[3]  << 8));
    int16_t raw_ay = (int16_t)((uint16_t)raw[4]  | ((uint16_t)raw[5]  << 8));
    int16_t raw_az = (int16_t)((uint16_t)raw[6]  | ((uint16_t)raw[7]  << 8));
    int16_t raw_gx = (int16_t)((uint16_t)raw[8]  | ((uint16_t)raw[9]  << 8));
    int16_t raw_gy = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));
    int16_t raw_gz = (int16_t)((uint16_t)raw[12] | ((uint16_t)raw[13] << 8));

    /* Accel +/-4g: 8192 LSB/g -> milli-g */
    out->ax_mg = (int32_t)(((int64_t)raw_ax * 1000) / 8192);
    out->ay_mg = (int32_t)(((int64_t)raw_ay * 1000) / 8192);
    out->az_mg = (int32_t)(((int64_t)raw_az * 1000) / 8192);

    /* Gyro +/-512 dps: 64 LSB/dps -> deci-dps (0.1 deg/s) */
    out->gx_ddps = (int32_t)(((int64_t)raw_gx * 10) / 64);
    out->gy_ddps = (int32_t)(((int64_t)raw_gy * 10) / 64);
    out->gz_ddps = (int32_t)(((int64_t)raw_gz * 10) / 64);

    /* Temperature: 256 LSB/degC -> 0.1 degC */
    out->temp_dc = (int32_t)(((int64_t)raw_t * 10) / 256);

    /* Tilt angles in 0.1 deg */
    float ax = (float)out->ax_mg;
    float ay = (float)out->ay_mg;
    float az = (float)out->az_mg;
    const float rad2ddeg = 572.9578f; /* 180/pi * 10 */
    out->roll_ddeg  = (int32_t)(atan2f(ay, sqrtf(ax * ax + az * az) + 0.001f) * rad2ddeg);
    out->pitch_ddeg = (int32_t)(atan2f(-ax, sqrtf(ay * ay + az * az) + 0.001f) * rad2ddeg);
    return true;
}
