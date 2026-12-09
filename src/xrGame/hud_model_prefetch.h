#pragma once
// The first-person (HUD) model of an item loads lazily on its first use (CHudItem::HudItemData ->
// attachable_hud_item::load), on the main or game thread: 50-150 ms the first time an item is handed over, picked
// up or read by a script. It is loaded ahead, off those threads, as soon as the actor is about to own the item:
// with the spawn antifreeze prefetch for spawned items, as a background task for pickups.

// the item section's first-person model (its hud section's item_visual), or nullptr
LPCSTR hud_model_of(const shared_str& item_section);
// registers the model's base in the model pool, with HUD shaders; any thread
void hud_model_load(LPCSTR visual);
// pickups: loads the item's first-person model on a worker
void hud_model_prefetch_async(const shared_str& item_section);
// level teardown: the worker loads finish before the model pool is cleared
void hud_model_prefetch_wait();
