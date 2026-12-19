#pragma once

// Windows
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <TlHelp32.h>

// DirectX 9 — base only, no D3DX (avoids June 2010 SDK requirement)
#include <d3d9.h>
#pragma comment(lib, "d3d9.lib")

// Standard
#include <string>
#include <vector>
#include <cstdint>
#include <functional>
