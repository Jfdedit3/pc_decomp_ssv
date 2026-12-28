#ifndef SS_PAD_LABELS_H
#define SS_PAD_LABELS_H
#include <stdint.h>
#include "splitsecond_pad.h"
enum { SS_PROMPT_TOUCH, SS_PROMPT_KEYBOARD, SS_PROMPT_PAD };
const char *ss_pad_button_name(unsigned button);
const char *ss_pad_object_name(unsigned object);
const char *ss_pad_label(const char *key, unsigned language);
int ss_pad_meaningful(ss_pad_source previous, ss_pad_source next);
void ss_pad_source_set(unsigned source, unsigned slot);
unsigned ss_pad_source_get(void);
unsigned ss_pad_source_slot(void);
void ss_pad_connected(unsigned slot, int connected);
int ss_pad_present(void);
uint32_t ss_pad_dictionary(uint32_t key, int controls);
uint32_t ss_pad_pov_key(uint32_t code, uint32_t degrees);
uint32_t ss_pad_binding_key(uint32_t kind, uint32_t code);
void ss_pad_prompts_frame(void);
#endif
