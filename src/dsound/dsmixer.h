/*
 * DirectSound software mixer
 *
 * Copyright 2000 Michal Necasek
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#ifndef __MIXER_H__
#define __MIXER_H__

// mixes cbMix bytes into the primary buffer; returns their start offset
ULONG MixCallback(ULONG cbMix);

#endif
