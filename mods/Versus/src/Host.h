#pragma once

// The embedded match server (Rust, versus/host).
extern "C" int versus_host_start(unsigned short p_Port); // 0 = ok, 1 = port in use, 2 = other failure
extern "C" void versus_host_stop();
