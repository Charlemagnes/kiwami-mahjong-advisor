#include "core/mjai_tracker.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace mj {

namespace {

constexpr std::array<const char*, 37> kMjaiTileNames = {
    "1m", "2m", "3m", "4m", "5m", "6m", "7m", "8m", "9m",
    "1p", "2p", "3p", "4p", "5p", "6p", "7p", "8p", "9p",
    "1s", "2s", "3s", "4s", "5s", "6s", "7s", "8s", "9s",
    "E",  "S",  "W",  "N",
    "P",  "F",  "C",
    "5mr", "5pr", "5sr",
};

const char* BakazeFromWind(int wind) {
    switch (wind) {
        case 0:  return "E";
        case 1:  return "S";
        case 2:  return "W";
        case 3:  return "N";
        default: return "E";
    }
}

std::string FormatTileArrayJson(const std::vector<std::string>& tiles) {
    std::string json = "[";
    for (size_t i = 0; i < tiles.size(); ++i) {
        if (i > 0) json += ',';
        json += '"';
        json += tiles[i];
        json += '"';
    }
    json += ']';
    return json;
}

TileInstance FindNewlyDrawnTile(const std::vector<TileInstance>& prev_hand,
                                const std::vector<TileInstance>& cur_hand) {
    std::vector<bool> matched(prev_hand.size(), false);
    for (const auto& cur_tile : cur_hand) {
        bool found = false;
        for (size_t j = 0; j < prev_hand.size(); ++j) {
            if (matched[j]) continue;
            if (cur_tile.kiwami_id >= 0 && prev_hand[j].kiwami_id >= 0) {
                if (cur_tile.kiwami_id == prev_hand[j].kiwami_id) {
                    matched[j] = true;
                    found = true;
                    break;
                }
            } else if (cur_tile.tile34 == prev_hand[j].tile34) {
                matched[j] = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return cur_tile;
        }
    }
    return cur_hand.back();
}

} // namespace

int MjaiTileIdFromTile(const TileInstance& tile, bool red_dora_enabled) {
    if (!IsValidTile34(tile.tile34)) {
        return -1;
    }
    if (red_dora_enabled) {
        if (tile.kiwami_id >= 0) {
            if (tile.kiwami_id == 16) return 34; // 5mr
            if (tile.kiwami_id == 88) return 35; // 5pr (89 normalized to normal 5p)
            if (tile.kiwami_id == 52) return 36; // 5sr
        } else if (tile.is_red5) {
            if (tile.tile34 == 4)  return 34;
            if (tile.tile34 == 13) return 35;
            if (tile.tile34 == 22) return 36;
        }
    }
    return tile.tile34;
}

std::string TileToMjaiString(const TileInstance& tile, bool red_dora_enabled) {
    const int id = MjaiTileIdFromTile(tile, red_dora_enabled);
    if (id < 0 || id >= static_cast<int>(kMjaiTileNames.size())) {
        return "";
    }
    return kMjaiTileNames[static_cast<size_t>(id)];
}

void MjaiTracker::Reset() {
    has_round_ = false;
    synced_ = false;
    round_ended_ = false;

    prev_round_wind_ = -1;
    prev_kyoku_ = -1;
    prev_honba_ = -1;
    prev_dealer_seat_ = -1;
    prev_wall_ = 70;

    prev_state_ = GameState{};

    pending_reach_actor_ = -1;
    human_reach_awaiting_dahai_ = false;
    reach_emitted_.fill(false);
    last_drawn_id_.fill(-1);

    last_discard_actor_ = -1;
    last_discard_kiwami_id_ = -1;
    last_discard_tile34_ = -1;
    last_actor_ = 0;

    synthetic_red5p_emitted_ = false;
    red5p_primary_kiwami_id_ = -1;
}

std::string MjaiTracker::FormatTile(const TileInstance& tile, bool red_dora_enabled) {
    if (red_dora_enabled && tile.tile34 == 13) {
        if (tile.kiwami_id == 88 || tile.kiwami_id == 89) {
            if (red5p_primary_kiwami_id_ < 0) {
                red5p_primary_kiwami_id_ = tile.kiwami_id;
            }
            return (tile.kiwami_id == red5p_primary_kiwami_id_) ? "5pr" : "5p";
        }
        if (tile.kiwami_id < 0 && tile.is_red5) {
            if (synthetic_red5p_emitted_) {
                return "5p";
            }
            synthetic_red5p_emitted_ = true;
            return "5pr";
        }
    }
    return TileToMjaiString(tile, red_dora_enabled);
}

MjaiTracker::UpdateOutput MjaiTracker::ProcessState(const GameState& state) {
    UpdateOutput out;

    // 1. Inactive or invalid human seat -> reset
    if (!state.active || state.human_seat < 0 || state.human_seat >= 4) {
        Reset();
        return out;
    }

    // 2. Dealing / pre-deal / round-end / match-end
    if (state.IsDealingOrPreDeal() || state.IsRoundOrMatchOver()) {
        if (synced_ && state.IsRoundOrMatchOver()) {
            round_ended_ = true;
        }
        out.player_id = state.human_seat;
        return out;
    }

    // 3. New round detection
    const bool new_round =
        !has_round_ ||
        state.round_wind != prev_round_wind_ ||
        state.kyoku != prev_kyoku_ ||
        state.honba != prev_honba_ ||
        state.dealer_seat != prev_dealer_seat_ ||
        (state.wall_remaining >= 68 && prev_wall_ < 60);

    if (new_round) {
        has_round_ = true;
        round_ended_ = false;
        prev_round_wind_ = state.round_wind;
        prev_kyoku_ = state.kyoku;
        prev_honba_ = state.honba;
        prev_dealer_seat_ = state.dealer_seat;

        pending_reach_actor_ = -1;
        human_reach_awaiting_dahai_ = false;
        reach_emitted_.fill(false);
        last_drawn_id_.fill(-1);

        last_discard_actor_ = -1;
        last_discard_kiwami_id_ = -1;
        last_discard_tile34_ = -1;
        last_actor_ = (state.dealer_seat >= 0 && state.dealer_seat < 4) ? state.dealer_seat : 0;
        synthetic_red5p_emitted_ = false;
        red5p_primary_kiwami_id_ = -1;

        out.round_reset = true;
        out.player_id = state.human_seat;

        bool all_tables_empty = true;
        for (int s = 0; s < 4; ++s) {
            if (!state.players[static_cast<size_t>(s)].melds.empty() ||
                !state.players[static_cast<size_t>(s)].discards.empty()) {
                all_tables_empty = false;
                break;
            }
        }

        const PlayerState& human = state.players[static_cast<size_t>(state.human_seat)];
        const bool can_sync =
            state.wall_remaining >= 69 &&
            all_tables_empty &&
            state.dora_indicators.size() >= 1 &&
            human.hand.size() >= 13 &&
            human.hand.size() <= 14;

        if (!can_sync) {
            synced_ = false;
            prev_state_ = state;
            prev_wall_ = state.wall_remaining;
            return out;
        }

        if (state.red_dora_enabled) {
            const size_t scan_count =
                (state.wall_remaining == 69 &&
                 state.dealer_seat == state.human_seat &&
                 human.hand.size() == 14)
                    ? 14
                    : std::min<size_t>(13, human.hand.size());
            for (size_t i = 0; i < scan_count; ++i) {
                const TileInstance& t = human.hand[i];
                if (t.tile34 == 13 && (t.kiwami_id == 88 || t.kiwami_id == 89)) {
                    red5p_primary_kiwami_id_ = t.kiwami_id;
                    break;
                }
            }
        }

        // Emit start_kyoku
        std::string ev = "{\"type\":\"start_kyoku\",\"bakaze\":\"";
        ev += BakazeFromWind(state.round_wind);
        ev += "\",\"dora_marker\":\"";
        ev += FormatTile(state.dora_indicators[0], state.red_dora_enabled);
        ev += "\",\"kyoku\":";
        ev += std::to_string(state.kyoku + 1);
        ev += ",\"honba\":";
        ev += std::to_string(state.honba);
        ev += ",\"kyotaku\":";
        ev += std::to_string(state.riichi_sticks);
        ev += ",\"oya\":";
        ev += std::to_string(state.dealer_seat);
        ev += ",\"scores\":[";
        for (int s = 0; s < 4; ++s) {
            if (s > 0) ev += ',';
            ev += std::to_string(state.players[static_cast<size_t>(s)].score);
        }
        ev += "],\"tehais\":[";
        for (int s = 0; s < 4; ++s) {
            if (s > 0) ev += ',';
            std::vector<std::string> tehai;
            tehai.reserve(13);
            if (s == state.human_seat) {
                for (size_t i = 0; i < 13; ++i) {
                    tehai.push_back(FormatTile(human.hand[i], state.red_dora_enabled));
                }
            } else {
                for (size_t i = 0; i < 13; ++i) {
                    tehai.emplace_back("?");
                }
            }
            ev += FormatTileArrayJson(tehai);
        }
        ev += "]}";
        out.events.push_back(std::move(ev));

        // If dealer already holds the 14th tile at wall_remaining == 69, emit opening tsumo.
        if (state.wall_remaining == 69 &&
            state.dealer_seat >= 0 && state.dealer_seat < 4 &&
            state.players[static_cast<size_t>(state.dealer_seat)].hand.size() == 14) {
            const int oya = state.dealer_seat;
            const TileInstance& drawn = state.players[static_cast<size_t>(oya)].hand[13];
            const std::string pai = (oya == state.human_seat)
                ? FormatTile(drawn, state.red_dora_enabled)
                : std::string("?");
            out.events.push_back(
                "{\"type\":\"tsumo\",\"actor\":" + std::to_string(oya) +
                ",\"pai\":\"" + pai + "\"}");
            last_drawn_id_[static_cast<size_t>(oya)] = drawn.kiwami_id;
        }

        synced_ = true;
        out.synced = true;
        prev_state_ = state;
        prev_wall_ = state.wall_remaining;
        return out;
    }

    // 4. Incremental same-round diff
    if (!synced_ || round_ended_) {
        out.player_id = state.human_seat;
        return out;
    }

    out.synced = true;
    out.player_id = state.human_seat;

    // Ron animation guard: winner's last hand tile equals another seat's last discard.
    for (int h = 0; h < 4; ++h) {
        const auto& h_hand = state.players[static_cast<size_t>(h)].hand;
        if (h_hand.empty() || h_hand.back().kiwami_id < 0) continue;
        const int last_h_id = h_hand.back().kiwami_id;
        for (int d = 0; d < 4; ++d) {
            if (d == h) continue;
            const auto& d_disc = state.players[static_cast<size_t>(d)].discards;
            if (!d_disc.empty() && d_disc.back().kiwami_id == last_h_id) {
                round_ended_ = true;
                out.synced = false;
                return out;
            }
        }
    }

    auto flush_reach_accepted = [&]() {
        if (pending_reach_actor_ >= 0) {
            out.events.push_back(
                "{\"type\":\"reach_accepted\",\"actor\":" +
                std::to_string(pending_reach_actor_) + "}");
            pending_reach_actor_ = -1;
        }
    };

    const int start_actor = (last_actor_ >= 0 && last_actor_ < 4) ? last_actor_ : 0;

    // A. Human Riichi declared (riichi_state == 2 before discard)
    const int human_seat = state.human_seat;
    if (state.Human().IsDeclaringRiichi() && !reach_emitted_[static_cast<size_t>(human_seat)]) {
        out.events.push_back(
            "{\"type\":\"reach\",\"actor\":" + std::to_string(human_seat) + "}");
        reach_emitted_[static_cast<size_t>(human_seat)] = true;
        human_reach_awaiting_dahai_ = true;
    }

    // B. New Discards
    for (int offset = 0; offset < 4; ++offset) {
        const int s = (start_actor + offset) % 4;
        const size_t si = static_cast<size_t>(s);
        const PlayerState& cur = state.players[si];
        const PlayerState& prev = prev_state_.players[si];
        if (cur.discards.size() <= prev.discards.size()) continue;

        for (size_t i = prev.discards.size(); i < cur.discards.size(); ++i) {
            const TileInstance& disc = cur.discards[i];
            if (!reach_emitted_[si] && (cur.IsRiichi() || cur.IsDeclaringRiichi())) {
                out.events.push_back(
                    "{\"type\":\"reach\",\"actor\":" + std::to_string(s) + "}");
                reach_emitted_[si] = true;
                pending_reach_actor_ = s;
            }

            const bool tsumogiri =
                (last_drawn_id_[si] >= 0 &&
                 disc.kiwami_id >= 0 &&
                 disc.kiwami_id == last_drawn_id_[si]);

            const std::string pai = FormatTile(disc, state.red_dora_enabled);
            out.events.push_back(
                "{\"type\":\"dahai\",\"actor\":" + std::to_string(s) +
                ",\"pai\":\"" + pai +
                "\",\"tsumogiri\":" + (tsumogiri ? "true" : "false") + "}");

            if (s == human_seat && human_reach_awaiting_dahai_) {
                pending_reach_actor_ = s;
                human_reach_awaiting_dahai_ = false;
            }

            last_discard_actor_ = s;
            last_discard_kiwami_id_ = disc.kiwami_id;
            last_discard_tile34_ = disc.tile34;
            last_drawn_id_[si] = -1;
            last_actor_ = s;
        }
    }

    // C. New Melds and Kakan upgrades
    for (int offset = 0; offset < 4; ++offset) {
        const int s = (start_actor + offset) % 4;
        const size_t si = static_cast<size_t>(s);
        const PlayerState& cur = state.players[si];
        const PlayerState& prev = prev_state_.players[si];

        // Kakan upgrades on existing meld indices
        const size_t shared_melds = std::min(prev.melds.size(), cur.melds.size());
        for (size_t i = 0; i < shared_melds; ++i) {
            const Meld& prev_meld = prev.melds[i];
            const Meld& cur_meld = cur.melds[i];
            const bool upgraded_to_kakan =
                prev_meld.type == MeldType::Pon &&
                prev_meld.tiles.size() == 3 &&
                (cur_meld.type == MeldType::Kakan || cur_meld.type == MeldType::Daiminkan) &&
                cur_meld.tiles.size() == 4;
            if (upgraded_to_kakan) {
                if (cur_meld.tiles.empty()) continue;
                int added_idx = static_cast<int>(cur_meld.tiles.size()) - 1;
                for (size_t k = 0; k < cur_meld.tiles.size(); ++k) {
                    const TileInstance& ct = cur_meld.tiles[k];
                    if (ct.kiwami_id < 0) continue;
                    bool in_prev = false;
                    for (const auto& pt : prev_meld.tiles) {
                        if (pt.kiwami_id == ct.kiwami_id) {
                            in_prev = true;
                            break;
                        }
                    }
                    if (!in_prev) {
                        added_idx = static_cast<int>(k);
                        break;
                    }
                }
                const std::string pai =
                    FormatTile(cur_meld.tiles[static_cast<size_t>(added_idx)], state.red_dora_enabled);
                std::vector<std::string> consumed;
                consumed.reserve(prev_meld.tiles.size());
                for (const auto& pt : prev_meld.tiles) {
                    consumed.push_back(FormatTile(pt, state.red_dora_enabled));
                }
                out.events.push_back(
                    "{\"type\":\"kakan\",\"actor\":" + std::to_string(s) +
                    ",\"pai\":\"" + pai +
                    "\",\"consumed\":" + FormatTileArrayJson(consumed) + "}");
                last_drawn_id_[si] = -1;
                last_actor_ = s;
            }
        }

        // Newly added melds
        for (size_t i = prev.melds.size(); i < cur.melds.size(); ++i) {
            const Meld& meld = cur.melds[i];
            if (meld.tiles.empty()) continue;

            if (meld.type == MeldType::Chi ||
                meld.type == MeldType::Pon ||
                meld.type == MeldType::Daiminkan) {
                flush_reach_accepted();

                size_t pai_idx = 0;
                bool found_called = false;
                if (last_discard_kiwami_id_ >= 0) {
                    for (size_t k = 0; k < meld.tiles.size(); ++k) {
                        if (meld.tiles[k].kiwami_id == last_discard_kiwami_id_) {
                            pai_idx = k;
                            found_called = true;
                            break;
                        }
                    }
                }
                if (!found_called && last_discard_tile34_ >= 0) {
                    for (size_t k = 0; k < meld.tiles.size(); ++k) {
                        if (meld.tiles[k].tile34 == last_discard_tile34_) {
                            pai_idx = k;
                            break;
                        }
                    }
                }

                const std::string pai = FormatTile(meld.tiles[pai_idx], state.red_dora_enabled);
                std::vector<std::string> consumed;
                consumed.reserve(meld.tiles.size() - 1);
                for (size_t k = 0; k < meld.tiles.size(); ++k) {
                    if (k == pai_idx) continue;
                    consumed.push_back(FormatTile(meld.tiles[k], state.red_dora_enabled));
                }

                const int target = (last_discard_actor_ >= 0) ? last_discard_actor_ : ((s + 3) % 4);
                const char* type_str = "pon";
                if (meld.type == MeldType::Chi) {
                    type_str = "chi";
                } else if (meld.type == MeldType::Daiminkan) {
                    type_str = "daiminkan";
                }

                out.events.push_back(
                    std::string("{\"type\":\"") + type_str +
                    "\",\"actor\":" + std::to_string(s) +
                    ",\"target\":" + std::to_string(target) +
                    ",\"pai\":\"" + pai +
                    "\",\"consumed\":" + FormatTileArrayJson(consumed) + "}");
                last_drawn_id_[si] = -1;
                last_actor_ = s;
            } else if (meld.type == MeldType::Ankan) {
                std::vector<std::string> consumed;
                consumed.reserve(meld.tiles.size());
                for (const auto& t : meld.tiles) {
                    consumed.push_back(FormatTile(t, state.red_dora_enabled));
                }
                out.events.push_back(
                    "{\"type\":\"ankan\",\"actor\":" + std::to_string(s) +
                    ",\"consumed\":" + FormatTileArrayJson(consumed) + "}");
                last_drawn_id_[si] = -1;
                last_actor_ = s;
            } else if (meld.type == MeldType::Kakan) {
                const size_t n = meld.tiles.size();
                const std::string pai = FormatTile(meld.tiles[n - 1], state.red_dora_enabled);
                std::vector<std::string> consumed;
                consumed.reserve(n - 1);
                for (size_t k = 0; k + 1 < n; ++k) {
                    consumed.push_back(FormatTile(meld.tiles[k], state.red_dora_enabled));
                }
                out.events.push_back(
                    "{\"type\":\"kakan\",\"actor\":" + std::to_string(s) +
                    ",\"pai\":\"" + pai +
                    "\",\"consumed\":" + FormatTileArrayJson(consumed) + "}");
                last_drawn_id_[si] = -1;
                last_actor_ = s;
            }
        }
    }

    // D. New Dora Indicators
    if (state.dora_indicators.size() > prev_state_.dora_indicators.size()) {
        for (size_t i = prev_state_.dora_indicators.size(); i < state.dora_indicators.size(); ++i) {
            const std::string marker = FormatTile(state.dora_indicators[i], state.red_dora_enabled);
            out.events.push_back(
                "{\"type\":\"dora\",\"dora_marker\":\"" + marker + "\"}");
        }
    }

    // E. New Draws
    for (int offset = 0; offset < 4; ++offset) {
        const int s = (start_actor + offset) % 4;
        const size_t si = static_cast<size_t>(s);
        const PlayerState& cur = state.players[si];
        const PlayerState& prev = prev_state_.players[si];

        if (cur.hand.size() > prev.hand.size() &&
            cur.hand.size() + 3 * cur.melds.size() == 14) {
            flush_reach_accepted();
            if (s == human_seat) {
                const TileInstance drawn = FindNewlyDrawnTile(prev.hand, cur.hand);
                last_drawn_id_[si] = drawn.kiwami_id;
                const std::string pai = FormatTile(drawn, state.red_dora_enabled);
                out.events.push_back(
                    "{\"type\":\"tsumo\",\"actor\":" + std::to_string(s) +
                    ",\"pai\":\"" + pai + "\"}");
            } else {
                last_drawn_id_[si] = cur.hand.empty() ? -1 : cur.hand.back().kiwami_id;
                out.events.push_back(
                    "{\"type\":\"tsumo\",\"actor\":" + std::to_string(s) +
                    ",\"pai\":\"?\"}");
            }
            last_actor_ = s;
        }
    }

    prev_state_ = state;
    prev_wall_ = state.wall_remaining;
    return out;
}

} // namespace mj
