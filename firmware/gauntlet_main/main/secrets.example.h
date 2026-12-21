// Copy this file to secrets.h and fill in your values. secrets.h is git-ignored.
#pragma once

#define WIFI_SSID            "your-wifi-name"
#define WIFI_PASSWORD        "your-wifi-password"

// https://console.anthropic.com -> API keys
#define ANTHROPIC_API_KEY    "sk-ant-..."
#define CLAUDE_MODEL         "claude-opus-5-5"

// https://elevenlabs.io -> Profile -> API keys
#define ELEVENLABS_API_KEY   "..."
#define ELEVENLABS_VOICE_ID  "21m00Tcm4TlvDq8ikWAM"   // any voice ID from your ElevenLabs voice library
#define ELEVENLABS_TTS_MODEL "eleven_flash_v2_5"      // low-latency TTS model
#define ELEVENLABS_STT_MODEL "scribe_v2"

// Shared secret for the gauntlet <-> PC dongle radio link. Use a long random string and
// put the SAME value in firmware/pc_dongle/pc_dongle/config.h
#define LINK_SECRET          "change-me-to-a-long-random-phrase"
