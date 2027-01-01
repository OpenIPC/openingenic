/* What sample_pwm_core offers to sample_pwm_hal on a new kernel, in place of the kernel's PWM interface */
#ifndef __SAMPLE_PWM_H__
#define __SAMPLE_PWM_H__

#include <linux/pwm.h>

struct pwm_device *sample_pwm_get(int id);
int sample_pwm_config(struct pwm_device *pwm, int duty_ns, int period_ns);
int sample_pwm_set_polarity(struct pwm_device *pwm, enum pwm_polarity polarity);
int sample_pwm_enable(struct pwm_device *pwm);
void sample_pwm_disable(struct pwm_device *pwm);

#endif
