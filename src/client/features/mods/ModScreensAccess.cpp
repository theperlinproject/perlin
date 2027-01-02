#include "client/features/mods/ItemDetailRules.hpp"
#include "client/features/mods/ModScreensState.hpp"
#include "client/features/mods/ModViews.hpp"
#include "client/features/mods/ModTiming.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/ui/Hud.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/UiPatches.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace perlin {
    namespace {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        constexpr int kSlotEnd = inventory::kChest0 + inventory::kMaxContainerSlots;
        constexpr size_t kMaxTooltipLines = 64, kMaxTooltipBlocks = 8, kMaxGridCells = 256;

        bool IsJava(const GameSession& live) {
            return live.gameEdition() == SessionEdition::Java;
        }

        abi::ItemDetails DetailsOf(const GameSession& live, const session::ItemStackInfo& stack,
                                   std::span<const uint8_t> tag) {
            abi::ItemDetails out;
            if (stack.Empty())
                return out;
            const bool java = IsJava(live);
            const auto rules = ServerBlocks::Instance().ItemRules(stack.name);
            out.item = mods::ToItem(stack);
            out.numericId = stack.networkId;
            out.blockRuntimeId = static_cast<int32_t>(stack.blockRuntimeId);
            out.maxCount = rules.maxStack;
            out.maxDurability = stack.maxDamage.value_or(live.Rules().maxDurability(rules));
            out.colored = stack.hasColor;
            out.color = static_cast<uint32_t>(stack.color) & 0xFFFFFFu;
            out.mapId = stack.mapId.value_or(-1);
            out.canDestroy = stack.canDestroy;
            out.canPlaceOn = stack.canPlaceOn;
            out.nbtTags = static_cast<uint32_t>(std::max(0, stack.nbtTags));
            for (const auto& [id, level] : stack.enchants) {
                const std::string name = ui::EnchantmentLabel(id, 0, java);
                out.enchantments.push_back(
                    {id, mods::EnchantmentKey(name), level, ui::EnchantmentLabel(id, level, java)});
            }
            if (!java) {
                const std::string id = mods::ItemId(stack.name);
                if (id.ends_with("potion"))
                    out.potion = stack.aux;
                else if (id == "minecraft:arrow" && stack.aux > 0)
                    out.potion = stack.aux - 1;
            }
            if (const auto network = mods::NetworkTag(tag, java))
                mods::ReadTagDetails(mods::TagJson(*network), out);
            // Bundles keep their contents outside the tag.
            if (out.contents.empty())
                for (int32_t index = 0; const auto& stored : stack.contents) {
                    abi::ContainerStack inner;
                    inner.slot = index++;
                    inner.item.name = stored.name;
                    inner.item.aux = stored.aux;
                    inner.item.count = stored.count;
                    inner.item.customName = stored.customName;
                    out.contents.push_back(std::move(inner));
                }
            return out;
        }

        // The address of an actor's slot in the inventory of the player.
        int OwnSlot(const session::InventoryView& view, int slot) {
            using Slot = session::ActorItems::Slot;
            if (slot == Slot::MainHand)
                return view.selected;
            return slot == Slot::OffHand ? inventory::kOffhand : inventory::kArmor0 + slot - Slot::Head;
        }

        abi::EventContainerContent ReadContainer(const session::CarriedItems& carried) {
            const auto& view = carried.inventory;
            abi::EventContainerContent out;
            out.title = view.chestCustomName.empty() ? i18n::Tr(view.chestTitle) : view.chestCustomName;
            out.type = carried.contents.type;
            if (const auto& block = carried.contents.block) {
                out.hasPosition = true;
                out.x = (*block)[0];
                out.y = (*block)[1];
                out.z = (*block)[2];
            }
            const auto take = [&](const session::ItemStackInfo& stack, int slot) {
                if (!stack.Empty())
                    out.items.push_back({slot, mods::ToItem(stack)});
            };
            for (int slot = 0; slot < mods::HorseSize(view) && !view.chestOpen; ++slot)
                take(view.horse[slot], slot);
            for (int slot = 0; slot < mods::ChestSize(view); ++slot)
                take(view.chest[static_cast<size_t>(slot)], slot);
            return out;
        }

        bool Finite(std::initializer_list<float> values) {
            return std::ranges::all_of(values, [](float value) {
                return std::isfinite(value);
            });
        }

        ui::HudItem ShownItem(const abi::Item& item) {
            ui::HudItem out;
            const std::string id = mods::ItemId(item.name);
            if (id.empty() || item.count <= 0)
                return out;
            out.name = id;
            out.count = std::min(item.count, 9999);
            out.maxDamage = item.damage > 0 ? ServerBlocks::Instance().ItemRules(id).maxDurability : 0;
            out.aux = out.maxDamage > 0 ? item.damage : item.aux;
            out.enchanted = item.enchanted || !item.enchants.empty();
            return out;
        }

        std::vector<std::string> Shorten(std::vector<std::string> lines) {
            for (auto& line : lines)
                line.resize(std::min<size_t>(line.size(), 512));
            return lines;
        }
    }

    abi::Screen ModHost::ModScreensState::Now(const ModHost& host) {
        const abi::Screen screen = host.CurrentScreen();
        if (screen != abi::Screen::None || host.modLive)
            return screen;
        const std::string_view route = host.deps.screenFlags().route;
        return route.empty() || route == "loading" ? screen : abi::Screen::Menu;
    }

    // Transitions, placement, movement, routes, widgets and drags.
    void ModHost::ModScreensState::Register(ModHost& host) {
        ModScreensState& state = *this;
        const auto validScreens = [](const std::vector<abi::Screen>& screens) {
            return screens.size() <= 32 && std::ranges::all_of(screens, [](abi::Screen screen) {
                       return screen <= abi::Screen::Custom;
                   });
        };
        for (const Op op : {Op::PointerSlotGet, Op::SlotRectsGet, Op::RecipeBookGet, Op::ScreenWidgetsGet,
                            Op::ScreenRoutes, Op::ScreenRouteOpen, Op::ScreenClose})
            state.On(host, op, [&host, op](CallContext&, abi::Reader& r, abi::Writer& w) {
                return host.deps.applicationOp(op, r, w);
            });
        state.On(host, Op::RecipeBookSet, [&host, &state](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            const Status status = host.deps.applicationOp(Op::RecipeBookSet, r, w);
            if (status == Status::Ok) {
                state.bookPlugin = ctx.plugin;
                state.bookLeft = false;
            }
            return status;
        });

        ui::ScreenMotions() = [&host, &state]() -> std::optional<ui::ScreenMotion> {
            if (state.transitions.empty())
                return std::nullopt;
            const abi::Screen screen = Now(host);
            for (const auto& entry : std::views::reverse(state.transitions))
                if (entry.screens.empty() || std::ranges::contains(entry.screens, screen))
                    return entry.motion;
            return std::nullopt;
        };
        state.On(host, Op::ScreenTransitionSet,
                 [&state, validScreens](CallContext& ctx, abi::Reader& r, abi::Writer&) {
                     auto in = r.read<abi::ScreenTransitionSetRequest>();
                     const auto& t = in.transition;
                     const auto easing =
                         std::ranges::find(ui::kScreenEasings, t.easing.empty() ? "smooth" : t.easing);
                     if (!r.Ok() || r.Remaining() || !validScreens(in.screens) ||
                         !Finite({t.scaleFrom, t.offsetX, t.offsetY}) || t.openMs > 5000 ||
                         t.closeMs > 5000 || t.scaleFrom < 0.01f || t.scaleFrom > 10 ||
                         std::abs(t.offsetX) > 10000 || std::abs(t.offsetY) > 10000 ||
                         easing == ui::kScreenEasings.end())
                         return Status::BadArguments;
                     std::ranges::sort(in.screens);
                     const bool remove = t.openMs + t.closeMs == 0;
                     std::erase_if(state.transitions, [&](const auto& entry) {
                         return entry.plugin == ctx.plugin &&
                                (entry.screens == in.screens || (remove && in.screens.empty()));
                     });
                     if (!remove)
                         state.transitions.push_back({ctx.plugin,
                                                      std::move(in.screens),
                                                      {.open = std::chrono::milliseconds(t.openMs),
                                                       .close = std::chrono::milliseconds(t.closeMs),
                                                       .fade = t.fade,
                                                       .fadeBackground = t.fadeBackground,
                                                       .scaleFrom = t.scaleFrom,
                                                       .offsetX = t.offsetX,
                                                       .offsetY = t.offsetY,
                                                       .easing = *easing}});
                     return Status::Ok;
                 });
        state.On(host, Op::ScreenViewSet, [&state](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::ScreenViewSetRequest>();
            const auto& v = in.view;
            if (!r.Ok() || r.Remaining() || in.ticks < 0 ||
                !Finite({v.alpha, v.scale, v.dx, v.dy, v.dim, v.blur}) || v.alpha < 0 || v.alpha > 1 ||
                v.scale < 0.05f || v.scale > 10 || std::abs(v.dx) > 10000 || std::abs(v.dy) > 10000 ||
                v.dim > 1 || v.blur > 10)
                return Status::BadArguments;
            std::erase_if(state.views, [&](const auto& entry) {
                return entry.plugin == ctx.plugin;
            });
            const bool plain =
                v.alpha == 1 && v.scale == 1 && v.dx == 0 && v.dy == 0 && v.dim < 0 && v.blur < 0;
            if (!plain)
                state.views.push_back({ctx.plugin, v,
                                       in.ticks
                                           ? std::optional(mods::OverrideNow() + in.ticks * mods::kHostTick)
                                           : std::nullopt});
            return Status::Ok;
        });
        state.On(host, Op::ScreenMovementSet,
                 [&state, validScreens](CallContext& ctx, abi::Reader& r, abi::Writer&) {
                     auto in = r.read<abi::ScreenMovementSetRequest>();
                     if (!r.Ok() || r.Remaining() || in.screens.empty() || !validScreens(in.screens))
                         return Status::BadArguments;
                     auto& mine = state.movement[ctx.plugin];
                     for (const auto screen : in.screens) {
                         std::erase(mine, screen);
                         if (in.enabled)
                             mine.push_back(screen);
                     }
                     if (mine.empty())
                         state.movement.erase(ctx.plugin);
                     return Status::Ok;
                 });
        state.On(host, Op::ScreenWidgetPress,
                 [&host, &state](CallContext& ctx, abi::Reader& r, abi::Writer&) {
                     std::string id = r.str();
                     if (!r.Ok() || r.Remaining() || id.empty())
                         return Status::BadArguments;
                     abi::ScreenWidgetRect widget;
                     if (const Status status = FindWidget(host, id, widget); status != Status::Ok)
                         return status;
                     if (!widget.enabled || state.presses.size() >= 16)
                         return Status::Denied;
                     state.presses.push_back({ctx.plugin, std::move(id), host.deps.screenFlags().route});
                     return Status::Ok;
                 });
        const auto patchStatus = [](ui::patches::Result result) {
            using enum ui::patches::Result;
            return result == Ok     ? Status::Ok
                   : result == Bad  ? Status::BadArguments
                   : result == Full ? Status::Denied
                                    : Status::Unavailable;
        };
        state.On(host, Op::JsonUiPatch, [patchStatus](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::JsonUiPatchRequest>();
            if (!r.Ok() || r.Remaining() || in.id.empty() || in.id.size() > 128 || in.ticks < 0)
                return Status::BadArguments;
            return patchStatus(ui::patches::Set(
                ctx.plugin, in.id, in.file, in.json,
                in.ticks ? std::optional(mods::OverrideNow() + in.ticks * mods::kHostTick) : std::nullopt));
        });
        state.On(host, Op::JsonUiBindingSet, [patchStatus](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::JsonUiBindingSetRequest>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            return patchStatus(ui::patches::SetBinding(ctx.plugin, in.name, in.value));
        });
        state.On(host, Op::WindowDrag, [&state](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::WindowDragRequest>();
            if (!r.Ok() || r.Remaining() || in.id.empty() || in.id.size() > 128 ||
                !Finite({in.x, in.y, in.width, in.height}) || in.width < 0 || in.height < 0)
                return Status::BadArguments;
            const std::pair key{ctx.plugin, in.id};
            if (in.width == 0) {
                state.drags.erase(key);
                return Status::Ok;
            }
            if (!state.drags.contains(key) && std::ranges::count_if(state.drags, [&](const auto& entry) {
                                                  return entry.first.first == ctx.plugin;
                                              }) >= 64)
                return Status::Denied;
            auto& drag = state.drags[key];
            drag.x = in.x;
            drag.y = in.y;
            drag.width = in.width;
            drag.height = in.height;
            return Status::Ok;
        });
        state.On(host, Op::WindowDragGet, [&state](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            const std::string id = r.str();
            if (!r.Ok() || r.Remaining() || id.empty())
                return Status::BadArguments;
            const auto drag = state.drags.find({ctx.plugin, id});
            if (drag == state.drags.end())
                return Status::NotFound;
            w.write(abi::WindowDragGetResponse{drag->second.active, drag->second.dx, drag->second.dy});
            return Status::Ok;
        });
    }

    // The recipe book only takes changes while its screen is open.
    void ModHost::ModScreensState::ClearBook(ModHost& host) {
        abi::Writer now, request, ignored;
        abi::Reader none(nullptr, 0);
        if (host.deps.applicationOp(Op::RecipeBookGet, none, now) != Status::Ok)
            return;
        abi::Reader in(now.data.data(), now.data.size());
        const auto book = in.read<abi::RecipeBookGetResponse>();
        if (!book.available)
            return;
        request.write(abi::RecipeBookSetRequest{book.open, {}, {}, false});
        abi::Reader back(request.data.data(), request.data.size());
        bookLeft = host.deps.applicationOp(Op::RecipeBookSet, back, ignored) != Status::Ok;
    }

    Status ModHost::ModScreensState::FindWidget(ModHost& host, const std::string& id,
                                                abi::ScreenWidgetRect& out) {
        abi::Reader request(nullptr, 0);
        abi::Writer answer;
        if (const Status status = host.deps.applicationOp(Op::ScreenWidgetsGet, request, answer);
            status != Status::Ok)
            return status;
        abi::Reader in(answer.data.data(), answer.data.size());
        auto known = in.read<abi::ScreenWidgetsGetResponse>();
        const auto widget = std::ranges::find(known.widgets, id, &abi::ScreenWidgetRect::id);
        if (widget == known.widgets.end())
            return Status::NotFound;
        out = std::move(*widget);
        return Status::Ok;
    }

    // A press goes the way of a real one: move, down, up, and the pointer returns.
    void ModHost::ModScreensState::StepPress(ModHost& host, std::string_view route, float scale) {
        auto& press = presses.front();
        auto& input = host.deps.input;
        if (press.step < 2) {
            // The screen can close at any time, and a click must never reach the world behind it.
            abi::ScreenWidgetRect widget;
            if (route != press.route || FindWidget(host, press.id, widget) != Status::Ok || !widget.enabled) {
                if (press.step > 0)
                    input.MoveMouseInArea(press.backX, press.backY);
                presses.erase(presses.begin());
                return;
            }
            // The player holds the button. Letting go is theirs.
            if (input.IsMouseDown(0))
                return;
            if (press.step == 0) {
                press.backX = input.MouseX();
                press.backY = input.MouseY();
            }
            input.MoveMouseInArea((widget.x + widget.width / 2) * scale,
                                  (widget.y + widget.height / 2) * scale);
            if (press.step == 1)
                input.OnMouseDown(0, false);
        } else if (press.step == 2) {
            input.OnMouseUp(0, false);
        } else if (press.step > 4) { // the click counts some frames after the button is up
            input.MoveMouseInArea(press.backX, press.backY);
            presses.erase(presses.begin());
            return;
        }
        ++press.step;
    }

    void ModHost::ModScreensState::Pump(ModHost& host) {
        if (bookLeft)
            ClearBook(host);
        ui::patches::Expire(mods::OverrideNow());
        auto& deps = host.deps;
        const ScreenFlags flags = deps.screenFlags();
        const abi::Screen screen = Now(host);

        std::erase_if(views, [now = mods::OverrideNow()](const View& view) {
            return view.until && *view.until <= now;
        });
        ui::ScreenPlace place;
        if (!views.empty()) {
            const auto& v = views.back().view;
            place = {.alpha = v.alpha, .scale = v.scale, .dx = v.dx, .dy = v.dy, .dim = v.dim};
        }
        const float scale = host.modHud ? static_cast<float>(std::max(1, host.modHud->Scale())) : 1.0f;
        if (host.modHud) {
            auto& overlay = host.modHud->Overlay();
            overlay.SetScreenPlace(place);
            const auto seen = overlay.HasOverlay() ? overlay.PlacedTransform() : ui::draw::Affine{};
            deps.input.SetScreenMap({seen.a, seen.e * scale, seen.f * scale});
        }
        deps.inputManager.SetScreenMovement(!flags.typing && !deps.chat.IsOpen() && !host.WantsTextInput() &&
                                            std::ranges::any_of(movement, [&](const auto& entry) {
                                                return std::ranges::contains(entry.second, screen);
                                            }));

        if (!presses.empty())
            StepPress(host, flags.route, scale);

        const bool down = deps.input.MenuPrimaryDown();
        const float x = deps.input.MouseX() / scale, y = deps.input.MouseY() / scale;
        if (!down) {
            for (auto& [key, drag] : drags)
                drag.active = false;
        } else if (!pointerDown) {
            for (auto& [key, drag] : drags)
                if (x >= drag.x && y >= drag.y && x < drag.x + drag.width && y < drag.y + drag.height) {
                    drag.active = true;
                    drag.startX = x;
                    drag.startY = y;
                    drag.dx = drag.dy = 0;
                    break;
                }
        } else {
            for (auto& [key, drag] : drags)
                if (drag.active) {
                    drag.dx = x - drag.startX;
                    drag.dy = y - drag.startY;
                }
        }
        pointerDown = down;

        abi::EventScreenTransition next;
        next.screen = screen;
        next.route = screen == abi::Screen::Custom ? "custom" : flags.route;
        next.server = flags.server;
        if (next.screen != shown.screen || next.route != shown.route) {
            auto last = std::exchange(shown, next);
            if (!deps.manager.Wants(abi::Event::ScreenTransitioned))
                return;
            last.opening = false;
            next.opening = true;
            if (!last.route.empty())
                deps.manager.Dispatch<abi::Event::ScreenTransitioned>(last, 10.0);
            if (!next.route.empty())
                deps.manager.Dispatch<abi::Event::ScreenTransitioned>(next, 10.0);
        }
    }

    void ModHost::ApplyModScreenBlur(FrameParams& params, double menuScale) {
        if (const auto& views = screensArea->views; !views.empty() && views.back().view.blur >= 0)
            params.menuBlur = views.back().view.blur * static_cast<float>(menuScale);
    }

    void ModHost::SetupModScreens() {
        screensArea = std::make_shared<ModScreensState>();
        ModScreensState& state = *screensArea;
        state.Register(*this);

        const auto pointerSlot = [this]() -> std::optional<int> {
            abi::Reader request(nullptr, 0);
            abi::Writer answer;
            if (!deps.applicationOp || deps.applicationOp(Op::PointerSlotGet, request, answer) != Status::Ok)
                return std::nullopt;
            abi::Reader in(answer.data.data(), answer.data.size());
            const auto slot = in.read<abi::PointerSlot>();
            return in.Ok() && slot.found ? std::optional(slot.slot) : std::nullopt;
        };
        // The stack that a call names, or why there is none.
        const auto find = [this, pointerSlot](int slot, int& address) -> const session::ItemStackInfo* {
            if (slot == -1)
                slot = pointerSlot().value_or(-1);
            const auto& view = modLive->Carried().inventory;
            address = slot;
            return mods::ValidSlot(view, slot) ? session::StackAt(view, slot) : nullptr;
        };

        state.On(*this, Op::ItemDetailsGet, [this, find](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::ItemDetailsGetRequest>();
            if (!r.Ok() || r.Remaining() || in.slot < -1 || in.slot >= kSlotEnd)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            int address = -1;
            const auto* stack = find(in.slot, address);
            if (!stack)
                return Status::NotFound;
            w.write(DetailsOf(*modLive, *stack, modLive->StackTag(address)));
            return Status::Ok;
        });
        state.On(*this, Op::ItemNbtGet, [this, find](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::ItemNbtGetRequest>();
            if (!r.Ok() || r.Remaining() || in.slot < -1 || in.slot >= kSlotEnd)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            int address = -1;
            if (!find(in.slot, address))
                return Status::NotFound;
            abi::ItemNbtGetResponse out;
            if (const auto tag = mods::NetworkTag(modLive->StackTag(address), IsJava(*modLive))) {
                if (in.json) {
                    const std::string text = mods::TagJson(*tag).Dump();
                    out.data.assign(text.begin(), text.end());
                } else {
                    out.data = *tag;
                }
            }
            w.write(out);
            return Status::Ok;
        });
        state.On(*this, Op::ActorItemDetails, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::ActorItemDetailsRequest>();
            if (!r.Ok() || r.Remaining() || in.slot < 0 || in.slot >= session::ActorItems::kSlots)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            using Slot = session::ActorItems::Slot;
            if (in.actor == modLive->Movement().RuntimeId()) {
                const auto& view = modLive->Carried().inventory;
                const int address = OwnSlot(view, in.slot);
                const auto* stack = in.slot == Slot::Dropped ? nullptr : session::StackAt(view, address);
                if (!stack)
                    return Status::NotFound;
                w.write(DetailsOf(*modLive, *stack, modLive->StackTag(address)));
                return Status::Ok;
            }
            entity::Entity actor;
            if (!modLive->Entities().Find(in.actor, actor))
                return Status::NotFound;
            if (const auto* kept = modLive->ActorItems().Find(in.actor, in.slot);
                kept && !kept->item.Empty()) {
                w.write(DetailsOf(*modLive, kept->item, kept->tag));
                return Status::Ok;
            }
            // It came before the first plugin did, so only what is drawn is known.
            session::ItemStackInfo seen;
            seen.count = 1;
            if (in.slot == Slot::Dropped) {
                seen.name = actor.itemName;
                seen.count = std::max(1, actor.itemCount);
            } else if (in.slot >= Slot::Head) {
                seen.name = actor.armor[in.slot - Slot::Head];
            } else {
                seen.name = in.slot == Slot::MainHand ? actor.mainHand : actor.offHand;
                seen.aux = in.slot == Slot::MainHand ? actor.mainHandAux : actor.offHandAux;
            }
            if (!seen.name.empty())
                seen.name = mods::ItemId(seen.name);
            w.write(DetailsOf(*modLive, seen, {}));
            return Status::Ok;
        });
        state.On(*this, Op::ItemTraitsGet, [this, &state](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string name = r.str();
            const std::string id = mods::ItemId(name);
            if (!r.Ok() || r.Remaining() || id.empty())
                return Status::BadArguments;
            // Java servers send no list of items.
            if (modLive && !IsJava(*modLive) && !state.itemNames.contains(id)) {
                const auto now = Clock::now();
                if (now - state.itemNamesAt > std::chrono::seconds(1)) {
                    state.itemNamesAt = now;
                    state.itemNames.clear();
                    for (const auto& known : modLive->ItemNameList())
                        state.itemNames.insert(mods::ItemId(known));
                }
                if (!state.itemNames.empty() && !state.itemNames.contains(id))
                    return Status::NotFound;
            }
            const auto& blocks = ServerBlocks::Instance();
            abi::ItemTraits out = mods::TraitsOf(id, blocks.ItemRules(id));
            if (CustomItemDef custom; blocks.Item(id, custom))
                for (const auto& tag : custom.tags)
                    if (!std::ranges::contains(out.tags, tag))
                        out.tags.push_back(tag);
            w.write(out);
            return Status::Ok;
        });
        state.On(
            *this, Op::BlockEntityDetailsGet, [this, &state](CallContext&, abi::Reader& r, abi::Writer& w) {
                const auto in = r.read<abi::BlockEntityDetailsGetRequest>();
                if (!r.Ok() || r.Remaining())
                    return Status::BadArguments;
                if (!modLive)
                    return Status::Unavailable;
                abi::BlockEntityDetails out;
                BlockEntity entity;
                if (modLive->BlockEntities().Get(in.x, in.y, in.z, entity)) {
                    json::Value parsed;
                    if (std::string error; json::Value::Parse(entity.nbt, parsed, error))
                        out = mods::ReadBlockEntity(parsed);
                    out.found = true;
                    if (out.type.empty())
                        out.type = entity.id;
                    out.nbt = std::move(entity.bytes);
                }
                // Its screen showed what the server keeps out of the block data.
                if (const auto& seen = state.container; seen && seen->hasPosition && seen->x == in.x &&
                                                        seen->y == in.y && seen->z == in.z && out.found) {
                    out.items = seen->items;
                    out.itemsKnown = true;
                }
                w.write(out);
                return Status::Ok;
            });
        state.On(*this, Op::LastContainerGet, [this, &state](CallContext&, abi::Reader& r, abi::Writer& w) {
            const bool ender = r.read<bool>();
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            const auto& last = ender ? state.enderChest : state.container;
            if (!last)
                return Status::NotFound;
            w.write(*last);
            return Status::Ok;
        });

        state.On(*this, Op::SlotLockSet, [this, &state](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            auto slots = r.read<std::vector<int32_t>>();
            if (!r.Ok() || r.Remaining() || slots.size() > 256 || std::ranges::any_of(slots, [](int slot) {
                    return slot < 0 || slot >= kSlotEnd || slot == inventory::kCursor;
                }))
                return Status::BadArguments;
            if (slots.empty())
                state.locks.erase(ctx.plugin);
            else
                state.locks[ctx.plugin].assign(slots.begin(), slots.end());
            state.session = modLive;
            state.ApplyLocks();
            return Status::Ok;
        });
        state.On(*this, Op::SlotMoveMany, [this, &state](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::SlotMoveManyRequest>();
            if (!r.Ok() || r.Remaining() || in.moves.empty() || in.moves.size() > mods::SlotMoves::kMax)
                return Status::BadArguments;
            // The recipe output and the pointer are no places to swap with.
            const auto wrong = [](int slot) {
                return slot < 0 || slot >= kSlotEnd || slot == inventory::kOutput ||
                       slot == inventory::kCursor;
            };
            for (const auto& [from, to] : in.moves)
                if (wrong(from) || wrong(to) || from == to)
                    return Status::BadArguments;
            if (!modLive || modLive->Observers().replayMode || !modLive->Carried().window.open)
                return Status::Unavailable;
            const auto& carried = modLive->Carried();
            for (const auto& [from, to] : in.moves) {
                if (!mods::ValidSlot(carried.inventory, from) || !mods::ValidSlot(carried.inventory, to))
                    return Status::NotFound;
                if (carried.Locked(from) || carried.Locked(to))
                    return Status::Denied;
            }
            abi::SlotMoveManyResponse out;
            for (const auto& [from, to] : in.moves)
                out.queued += state.moves.Add(ctx.plugin, from, to, in.perTick);
            w.write(out);
            return Status::Ok;
        });

        ui::SetTooltipExtender([this, &state](const ui::HudItem& item) {
            if (!deps.manager.Wants(abi::Event::Tooltip) || state.tooltip)
                return ui::TooltipExtra{};
            if (item == state.tooltipItem && Clock::now() - state.tooltipAt < std::chrono::milliseconds(250))
                return state.tooltipShown;
            {
                std::lock_guard lock(modHooks.mutex);
                modHooks.tooltipLines.clear();
            }
            state.tooltip.emplace();
            abi::EventTooltip asked;
            asked.item = mods::ToItem(item);
            deps.manager.Dispatch<abi::Event::Tooltip>(asked, 20.0);
            std::lock_guard lock(modHooks.mutex);
            state.tooltip->lines = std::move(modHooks.tooltipLines);
            modHooks.tooltipLines.clear();
            state.tooltipShown = std::move(*state.tooltip);
            state.tooltip.reset();
            state.tooltipItem = item;
            state.tooltipAt = Clock::now();
            return state.tooltipShown;
        });
        state.On(*this, Op::TooltipStyleSet, [&state](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto style = r.read<abi::TooltipStyle>();
            if (!r.Ok() || r.Remaining() ||
                !Finite({style.scale, style.scrollX, style.scrollY, style.wrapWidth, style.alpha}) ||
                style.scale < 0.25f || style.scale > 4 || std::abs(style.scrollX) > 10000 ||
                std::abs(style.scrollY) > 10000 || style.wrapWidth < 0 || style.wrapWidth > 4000 ||
                style.alpha < 0 || style.alpha > 1)
                return Status::BadArguments;
            auto& styles = state.tooltipStyles;
            const auto mine =
                std::ranges::find(styles, ctx.plugin, &std::pair<std::string, abi::TooltipStyle>::first);
            const bool plain = style.scale == 1 && style.scrollX == 0 && style.scrollY == 0 &&
                               style.wrapWidth == 0 && !style.custom && style.alpha == 1;
            if (mine == styles.end()) {
                if (!plain)
                    styles.emplace_back(ctx.plugin, style);
            } else if (plain) {
                styles.erase(mine);
            } else {
                mine->second = style;
            }
            state.ApplyTooltipStyle();
            return Status::Ok;
        });
        state.On(*this, Op::TooltipReplace, [this, &state](CallContext&, abi::Reader& r, abi::Writer&) {
            auto lines = r.read<std::vector<std::string>>();
            if (!r.Ok() || r.Remaining() || lines.size() > kMaxTooltipLines)
                return Status::BadArguments;
            if (!state.tooltip)
                return Status::Unavailable;
            state.tooltip->replaced = Shorten(std::move(lines));
            std::lock_guard lock(modHooks.mutex);
            modHooks.tooltipLines.clear();
            return Status::Ok;
        });
        state.On(*this, Op::TooltipItems, [&state](CallContext&, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::TooltipItemsRequest>();
            if (!r.Ok() || r.Remaining() || in.columns < 1 || in.columns > 32 || in.rows < 1 ||
                in.rows > 32 || static_cast<size_t>(in.columns * in.rows) > kMaxGridCells ||
                in.items.size() > kMaxGridCells)
                return Status::BadArguments;
            if (!state.tooltip || state.tooltip->below.size() >= kMaxTooltipBlocks)
                return Status::Unavailable;
            auto block = std::make_shared<ui::TooltipBlock>();
            block->columns = in.columns;
            block->items.resize(static_cast<size_t>(in.columns * in.rows));
            block->width = in.columns * 18;
            block->height = in.rows * 18;
            for (const auto& stack : in.items)
                if (stack.slot >= 0 && static_cast<size_t>(stack.slot) < block->items.size())
                    block->items[static_cast<size_t>(stack.slot)] = ShownItem(stack.item);
            state.tooltip->below.push_back(std::move(block));
            return Status::Ok;
        });
        state.On(*this, Op::TooltipImageAdd, [this, &state](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto image = r.read<abi::TooltipImage>();
            if (!r.Ok() || r.Remaining() || !Finite({image.width, image.height}) || image.width < 1 ||
                image.width > 512 || image.height < 1 || image.height > 512)
                return Status::BadArguments;
            if (!state.tooltip)
                return Status::Unavailable;
            auto& blocks = image.above ? state.tooltip->above : state.tooltip->below;
            if (blocks.size() >= kMaxTooltipBlocks)
                return Status::Unavailable;
            const auto textures = deps.manager.GfxTextures();
            const auto found = std::ranges::find_if(textures, [&](const mods::GfxTexture& texture) {
                return texture.plugin == ctx.plugin && texture.id == image.texture && texture.rgba;
            });
            if (found == textures.end())
                return Status::NotFound;
            const std::string key = "plugin:" + ctx.plugin + ":" + std::to_string(image.texture) + ":" +
                                    std::to_string(found->version);
            if (auto& shown = state.images[{ctx.plugin, image.texture}]; shown != key) {
                if (!shown.empty())
                    state.oldImages.push_back(shown);
                shown = key;
                Texture copy;
                copy.width = found->width;
                copy.height = found->height;
                copy.pixels = *found->rgba;
                ui::UiAssets::Instance().SetHead(key, std::move(copy));
            }
            auto block = std::make_shared<ui::TooltipBlock>();
            block->image = "mchead:" + key;
            block->width = static_cast<int>(image.width);
            block->height = static_cast<int>(image.height);
            blocks.push_back(std::move(block));
            return Status::Ok;
        });
        state.On(*this, Op::TooltipRectGet, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            if (r.Remaining())
                return Status::BadArguments;
            abi::TooltipRectGetResponse out;
            if (const auto rect = modHud ? modHud->Overlay().TooltipRect() : std::nullopt) {
                out.visible = true;
                out.x = rect->x;
                out.y = rect->y;
                out.width = rect->w;
                out.height = rect->h;
            }
            w.write(out);
            return Status::Ok;
        });
    }

    void ModHost::PumpModScreens(GameSession* live) {
        auto& state = *screensArea;
        state.DropStopped(*this);
        const auto now = Clock::now();
        const bool plugins = deps.manager.HasPlugins();
        session::ActorItems::Keep() = plugins;
        BlockEntityStore::KeepBytes() = plugins;

        if (state.session != live) {
            state.session = live;
            state.moves.Clear();
            state.container.reset();
            state.enderChest.reset();
            state.contentsSeen = 0;
            state.containerOpen = false;
            state.itemNames.clear();
            state.ApplyLocks();
        }
        if (auto* hud = modHud; hud && !state.oldImages.empty())
            std::erase_if(state.oldImages, [&](const std::string& key) {
                return hud->Overlay().ReleaseImage("mchead:" + key);
            });
        state.Pump(*this);
        if (!live || !plugins)
            return;

        if (now >= state.nextActorSweep) {
            state.nextActorSweep = now + std::chrono::seconds(5);
            live->ActorItems().Prune([&](uint64_t actor) {
                entity::Entity found;
                return live->Entities().Find(actor, found);
            });
        }

        auto& carried = live->Carried();
        if (carried.window.open)
            state.moves.Step(live->Inventory(), carried, now);
        else
            state.moves.Clear();

        const bool open = carried.inventory.chestOpen || carried.inventory.horseOpen;
        const auto keep = [&](abi::EventContainerContent content) -> const abi::EventContainerContent& {
            return (content.type == "ender_chest" ? state.enderChest : state.container)
                .emplace(std::move(content));
        };
        if (carried.contents.serial != state.contentsSeen) {
            state.contentsSeen = carried.contents.serial;
            if (open) {
                state.containerOpen = true;
                state.nextContainerRead = now + std::chrono::milliseconds(250);
                const auto content = keep(ReadContainer(carried));
                if (deps.manager.Wants(abi::Event::ContainerContent))
                    deps.manager.Dispatch<abi::Event::ContainerContent>(content, 20.0);
            }
        } else if (state.containerOpen) {
            // What the player moves in or out belongs to it as well.
            if (!open)
                state.containerOpen = false;
            else if (now >= state.nextContainerRead) {
                state.nextContainerRead = now + std::chrono::milliseconds(250);
                keep(ReadContainer(carried));
            }
        }
    }

    // A plugin that fails can end on its own thread, but all of this belongs to the game thread.
    void ModHost::DropModScreens(const std::string& plugin) {
        std::lock_guard lock(screensArea->stoppedMutex);
        screensArea->stopped.push_back(plugin);
        screensArea->hasStopped = true;
    }

    void ModHost::ModScreensState::DropStopped(ModHost& host) {
        if (!hasStopped)
            return;
        std::vector<std::string> names;
        {
            std::lock_guard lock(stoppedMutex);
            names.swap(stopped);
            hasStopped = false;
        }
        for (const auto& name : names)
            Drop(host, name);
    }

    void ModHost::ModScreensState::Drop(ModHost& host, const std::string& plugin) {
        auto& state = *this;
        if (state.locks.erase(plugin))
            state.ApplyLocks();
        state.moves.Drop(plugin);
        std::erase_if(state.tooltipStyles, [&](const auto& entry) {
            return entry.first == plugin;
        });
        state.ApplyTooltipStyle();
        state.tooltipAt = {};
        const auto mine = [&](const auto& entry) {
            return entry.plugin == plugin;
        };
        std::erase_if(state.transitions, mine);
        std::erase_if(state.views, mine);
        state.movement.erase(plugin);
        // One that is down still has to come up.
        std::erase_if(state.presses, [&](const Press& press) {
            return press.plugin == plugin && press.step < 2;
        });
        ui::patches::Drop(plugin);
        std::erase_if(state.drags, [&](const auto& entry) {
            return entry.first.first == plugin;
        });
        if (state.bookPlugin == plugin) {
            state.bookPlugin.clear();
            state.bookLeft = true;
        }
        std::erase_if(state.images, [&](const auto& entry) {
            if (entry.first.first != plugin)
                return false;
            state.oldImages.push_back(entry.second);
            return true;
        });
    }
}
