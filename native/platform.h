#pragma once
#include "include/cef_app.h"

// The main executable starts a separate helper. CefInitialize is called here
// because CefMainArgs and sandbox setup differ across platforms.
bool InitializePlatform(CefSettings &settings, CefRefPtr<CefApp> app, bool ui);
void ConfigurePlatform(CefRefPtr<CefCommandLine> command, bool ui);
bool PlatformSupportsSharedTextures();
