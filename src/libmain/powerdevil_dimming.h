/** \file powerdevil_dimming.h
 *  Scheduled display dimming when running under KDE Powerdevil.
 */

#ifndef POWERDEVIL_DIMMING_H_
#define POWERDEVIL_DIMMING_H_

#ifdef __cplusplus
extern "C" {
#endif

/** Initializes the Powerdevil dimming thread if running under KDE Powerdevil. */
void powerdevil_dimming_init(void);

#ifdef __cplusplus
}
#endif

#endif /* POWERDEVIL_DIMMING_H_ */
