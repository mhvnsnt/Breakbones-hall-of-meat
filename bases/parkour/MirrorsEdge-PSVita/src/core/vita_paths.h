#pragma once

// Keep the app, renderer, and the checkpoint destination check in lockstep.
// Each build accepts one private data directory, including its own run.cfg.
#if defined(ME_VITA)
#define AMR_VITA_DATA_ROOT "ux0:data/MirrorsEdge"
#elif defined(AMR_VITA_PS3_DATA)
#define AMR_VITA_DATA_ROOT "ux0:data/amr-ps3"
#else
#define AMR_VITA_DATA_ROOT "ux0:data/amr"
#endif

#ifdef __vita__
// Match VitaSDK fopen. The updater-enabled UNSAFE eboot can get EINVAL with 0600.
#define AMR_VITA_FILE_CREATE_MODE 0777
#endif
