#pragma once
#include "app/types.h"
#include <string>

namespace zephyr::config {

// Returns %LOCALAPPDATA%\ZephyrAI (created if missing)
std::wstring get_app_data_dir();
std::wstring get_config_path();
std::wstring get_db_path();

// Populates sensible default endpoints & lightweight models for all providers
AppSettings make_default_settings();

// Loads settings from config.json (decrypting API keys via DPAPI)
AppSettings load_settings();

// Saves settings to config.json atomically (encrypting API keys via DPAPI)
bool save_settings(const AppSettings& s);

// Zeroes out decrypted API keys from memory
void clear_secrets(AppSettings& s);

} // namespace zephyr::config
