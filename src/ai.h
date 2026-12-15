#pragma once

#include "ai_provider.h"
#include "config.h"

#include <QAction>

#include <functional>

class QObject;
class QString;
class QWidget;
struct ai_providers;

// **The AI backends** (Kconfig AI, project.md #build-config): a local model
// through Ollama and Claude through Anthropic's API, which of them is used,
// the check a local model must pass, and the settings page for all of it.
// This is the component's one meeting point with the rest of hydra. Every
// feature that asks a model takes an `ai_provider` and already says why when
// it gets none; left out, the component gives none, with "this build has no
// AI" as the reason, and no code outside it tests whether it was built.
#ifdef CONFIG_AI
// The providers, made once, owned by `owner`.
ai_providers *ai_attach(QObject *owner);
// The provider the setting `mode` chooses, re-probed now; null with `why`
// when none answers. Shared: not for a job that outlives the caller.
ai_provider *ai_choose(ai_providers *ai, ai_choice mode, QString *why);
// A copy of `chosen` owned by `owner`, for work that runs on its own.
ai_provider *ai_own(ai_providers *ai, ai_provider *chosen, QObject *owner);
// The routine provider (Settings > AI, for small background work), as a
// copy owned by `owner`, with the routine model where one is named.
ai_provider *ai_routine(ai_providers *ai, QObject *owner, QString *why);
// Whether `provider` is one of the shared ones rather than a copy.
bool ai_is_shared(const ai_providers *ai, const ai_provider *provider);
// The load knob (#ai-jobs) on the shared providers.
void ai_set_load(ai_providers *ai, int percent);
// The routine local model on its own, owned by `owner`, handed to `ready`
// once it has been probed; never Claude (the feed's judge, #feed-judge).
void ai_routine_local(QObject *owner, std::function<void(ai_provider *)> ready);
// What a tally calls a model: "Ollama <model>", or the provider's name.
QString ai_model_id(const ai_provider *provider);
// Whether a local model may read the feed (#model-check); true for a
// provider that is not a local model, whose own gate applies.
bool ai_model_check_passes(const ai_provider *provider, QString *why);

// The settings dialog's AI page, its controls loaded, and the status line
// that sits under it unscrolled; null when the build has no AI.
QWidget *ai_settings_page(ai_providers *ai, QWidget **status);
void ai_settings_apply(QWidget *page);
void ai_settings_defaults(QWidget *page);
// An entry that does nothing but ask a model: offered as it is.
inline void ai_only(QAction *) {}
#else
inline ai_providers *ai_attach(QObject *) { return nullptr; }
inline ai_provider *ai_choose(ai_providers *, ai_choice, QString *why) {
	if (why)
		*why = QStringLiteral("This build has no AI (Kconfig AI).");
	return nullptr;
}
inline ai_provider *ai_own(ai_providers *, ai_provider *, QObject *) { return nullptr; }
inline ai_provider *ai_routine(ai_providers *ai, QObject *, QString *why) {
	return ai_choose(ai, ai_choice::automatic, why);
}
inline bool ai_is_shared(const ai_providers *, const ai_provider *) { return false; }
inline void ai_set_load(ai_providers *, int) {}
inline void ai_routine_local(QObject *, std::function<void(ai_provider *)>) {}
inline QString ai_model_id(const ai_provider *provider) {
	return provider ? provider->name() : QString();
}
inline bool ai_model_check_passes(const ai_provider *, QString *why) {
	if (why)
		*why = QStringLiteral("This build has no AI (Kconfig AI).");
	return false;
}
inline QWidget *ai_settings_page(ai_providers *, QWidget **) { return nullptr; }
inline void ai_settings_apply(QWidget *) {}
inline void ai_settings_defaults(QWidget *) {}
// An entry that does nothing but ask a model has nothing to offer in this
// build, so it is not shown.
inline void ai_only(QAction *action) {
	if (action)
		action->setVisible(false);
}
#endif
