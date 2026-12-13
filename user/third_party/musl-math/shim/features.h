/* Prizma shim: musl's libm only needs the `hidden` marker from features.h. The build
 * force-includes this file because libm.h uses `hidden` without including it. */
#pragma once
#define hidden
