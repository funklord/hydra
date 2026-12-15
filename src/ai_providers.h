#pragma once

class claude_provider;
class ollama_provider;

// Inside the AI component (Kconfig AI): the two shared providers, and what
// the settings file keeps for each. The rest of hydra reaches them only
// through ai.h; tests build one around providers of their own.
struct ai_providers {
	ollama_provider *local    = nullptr;
	claude_provider *external = nullptr;
};

// What is saved for each provider, read into it or written from it; either
// may be null. The API key is never in the file: claude_provider holds it
// in memory only.
void ai_load_settings(ollama_provider *local, claude_provider *external);
void ai_save_settings(ollama_provider *local, claude_provider *external);
