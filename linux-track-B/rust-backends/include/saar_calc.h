#ifndef SAAR_CALC_H
#define SAAR_CALC_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct CalcHandle CalcHandle;

/* Errors (-code): 1 syntax, 2 div by zero, 3 domain, 4 overflow, 5 unknown name,
   6 unknown function, 7 wrong args, 8 reserved name */

CalcHandle *saar_calc_new(void);
void        saar_calc_free(CalcHandle *h);

/* Evaluates "2+3*4", "sin(30)", "x=5", "0xFF & 0b1010", "200*10%", "5!", "ncr(5,2)" ...
   Writes formatted result (or error message) into out. Returns 0 or -code. */
int32_t saar_calc_eval(CalcHandle *h, const char *expr, char *out, size_t cap);
int32_t saar_calc_eval_f64(CalcHandle *h, const char *expr, double *result);

void    saar_calc_set_angle(CalcHandle *h, int32_t mode);      /* 0 deg, 1 rad, 2 grad */
double  saar_calc_mem(CalcHandle *h, int32_t op, double v);    /* 0 MC, 1 M+, 2 M-, 3 MR */
char   *saar_calc_history_json(CalcHandle *h);                 /* free with saar_calc_free_string */
void    saar_calc_clear_history(CalcHandle *h);
void    saar_calc_free_string(char *s);
int32_t saar_calc_format_base(double v, uint32_t base, char *out, size_t cap); /* programmer mode */

#ifdef __cplusplus
}
#endif
#endif
