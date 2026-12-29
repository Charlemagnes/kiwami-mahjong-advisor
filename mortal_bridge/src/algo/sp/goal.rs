use super::state::{InitState, State};
use super::tile::{DiscardTile, DrawTile};
use crate::algo::agari::{Agari, AgariCalculator};
use crate::algo::shanten;
use crate::tile::Tile;
use crate::{must_tile, t, tu8};
use std::cmp::Ordering;
use std::rc::Rc;

use ahash::AHashMap;
use tinyvec::ArrayVec;

const SHANTEN_THRES: i8 = 3;
const MAX_TILES_LEFT: usize = 34 * 4 - 1 - 13;
const PROB_EPS: f32 = 1e-6;

/// 裏ドラの乗る確率のテーブル
const URADORA_PROB_TABLE: [[f32; 13]; 5] = include!("../data/uradora_prob_table.txt");

type StateCache<const MAX_TSUMO: usize> =
    [AHashMap<State, Rc<Values<MAX_TSUMO>>>; SHANTEN_THRES as usize + 1];

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GoalObjective {
    StandardEV = 0,
    ManganProb = 1,
    HanemanProb = 2,
    FullStraightProb = 3,
    RiichiIppatsuProb = 4,
}

impl GoalObjective {
    #[must_use]
    pub fn from_u8(v: u8) -> Option<Self> {
        match v {
            0 => Some(Self::StandardEV),
            1 => Some(Self::ManganProb),
            2 => Some(Self::HanemanProb),
            3 => Some(Self::FullStraightProb),
            4 => Some(Self::RiichiIppatsuProb),
            _ => None,
        }
    }
}

#[derive(Debug, Clone)]
pub struct GoalCalcInput<'a> {
    pub tehai_len_div3: u8,
    pub chis: &'a [u8],
    pub pons: &'a [u8],
    pub minkans: &'a [u8],
    pub ankans: &'a [u8],
    pub dora_indicators: &'a [Tile],
    pub bakaze: u8,
    pub jikaze: u8,
    pub is_menzen: bool,
    pub can_riichi: bool,
    pub is_furiten: bool,
    pub kuitan_enabled: bool,
    pub min_han: u8,
    pub num_doras_in_fuuro: u8,
    pub objective: GoalObjective,
    pub ittsu_suit: i8,
    pub double_riichi_ok: bool,
    pub haitei_ok: bool,
}

#[derive(Debug, Clone, Copy)]
pub struct GoalCandidate {
    pub tile: Tile,
    pub shanten_after: i8,
    pub shanten_down: bool,
    pub recommend_riichi: bool,
    pub goal_prob: f32,
    pub goal_prob_riichi_now: f32,
    pub goal_prob_dama_hold: f32,
    pub win_prob: f32,
    pub tenpai_prob: f32,
    pub exp_points: f32,
    pub num_required_tiles: u8,
    pub ittsu_suit_used: i8,
}

#[derive(Debug, Clone)]
pub struct GoalCalcOutput {
    pub cur_shanten: i8,
    pub usable: bool,
    pub best_ittsu_suit: i8,
    pub candidates: Vec<GoalCandidate>,
}

#[derive(Clone)]
struct Values<const MAX_TSUMO: usize> {
    tenpai_probs: [f32; MAX_TSUMO],
    win_probs: [f32; MAX_TSUMO],
    goal_probs: [f32; MAX_TSUMO],
    exp_values: [f32; MAX_TSUMO],
}

#[derive(Debug, Clone, Copy, Default)]
struct WinTerminal {
    valid: bool,
    goal_prob: f32,
    exp_points: f32,
}

enum ScoresOrValues<const MAX_TSUMO: usize> {
    Scores([WinTerminal; 4]),
    Values(Rc<Values<MAX_TSUMO>>),
}

#[inline]
fn is_mangan_plus(fu: u8, han: u8) -> bool {
    han >= 5 || (han == 4 && fu >= 40) || (han == 3 && fu >= 70)
}

#[inline]
fn is_haneman_plus(han: u8) -> bool {
    han >= 6
}

#[inline]
fn clamp_prob(v: f32) -> f32 {
    if v.is_finite() {
        v.clamp(0.0, 1.0)
    } else {
        0.0
    }
}

#[inline]
fn clamp_finite(v: f32) -> f32 {
    if v.is_finite() { v } else { 0.0 }
}

fn safe_tsumo_total(is_oya: bool, fu: u8, han: u8) -> f32 {
    if han == 0 {
        return 0.0;
    }
    if han >= 5 {
        return Agari::Normal { fu: 0, han }
            .point(is_oya)
            .tsumo_total(is_oya) as f32;
    }
    let adj_fu = if han == 1 && fu < 30 { 30 } else { fu };
    let valid_fu = if adj_fu <= 20 {
        20
    } else if adj_fu <= 25 {
        25
    } else {
        (((adj_fu - 1) / 10 + 1) * 10).min(110)
    };
    Agari::Normal {
        fu: valid_fu,
        han,
    }
    .point(is_oya)
    .tsumo_total(is_oya) as f32
}

/// Exact O(1) shanten to a Full Straight (一気通貫) in `suit` (0=m, 1=p, 2=s).
/// Returns `None` if `suit` is invalid, too many non-Ittsu melds exist, or any
/// missing rank `1..=9` in `suit` has zero copies remaining in `tiles_in_wall`.
#[must_use]
pub fn calc_ittsu_shanten(
    tehai: &[u8; 34],
    tiles_in_wall: &[u8; 34],
    chis: &[u8],
    non_chi_meld_count: usize,
    suit: usize,
) -> Option<i8> {
    if suit >= 3 {
        return None;
    }

    let mut open_seg_mask = 0u8;
    let mut aligned_count = 0usize;
    for &c in chis {
        if c as usize / 9 == suit {
            let rank = c % 9;
            let bit = match rank {
                0 => 0b001,
                3 => 0b010,
                6 => 0b100,
                _ => 0,
            };
            if bit != 0 && (open_seg_mask & bit) == 0 {
                open_seg_mask |= bit;
                aligned_count += 1;
            }
        }
    }

    let non_ittsu_melds = chis.len().saturating_sub(aligned_count) + non_chi_meld_count;
    if non_ittsu_melds > 1 {
        return None;
    }

    let mut rem = *tehai;
    let mut missing_ittsu_tiles = 0u8;
    for seg in 0..3 {
        if (open_seg_mask & (1 << seg)) != 0 {
            continue;
        }
        for r in (seg * 3)..(seg * 3 + 3) {
            let tid = suit * 9 + r;
            if rem[tid] >= 1 {
                rem[tid] -= 1;
            } else {
                missing_ittsu_tiles += 1;
                if tiles_in_wall[tid] == 0 {
                    return None;
                }
            }
        }
    }

    let target_mentsu = (1 - non_ittsu_melds) as u8;
    let leftover = if target_mentsu == 0 {
        if rem.iter().any(|&c| c >= 2) {
            -1
        } else if rem.iter().enumerate().any(|(i, &c)| c >= 1 && tehai[i] < 4) {
            0
        } else {
            1
        }
    } else {
        let l = shanten::calc_normal(&rem, 1);
        if l == 0 && !rem.iter().enumerate().any(|(i, &c)| c >= 2 || (c == 1 && tehai[i] < 4)) {
            1
        } else {
            l
        }
    };

    Some(missing_ittsu_tiles as i8 + leftover)
}

fn build_tsumo_prob_table<const MAX_TSUMO: usize>(n_left_tiles: usize) -> [[f32; MAX_TSUMO]; 4] {
    let mut table = [[0.0f32; MAX_TSUMO]; 4];
    for (i, row) in table.iter_mut().enumerate() {
        for (j, v) in row.iter_mut().enumerate() {
            if n_left_tiles > j {
                *v = ((i + 1) as f32 / (n_left_tiles - j) as f32).clamp(0.0, 1.0);
            }
        }
    }
    table
}

fn build_not_tsumo_prob_table<const MAX_TSUMO: usize>(
    n_left_tiles: usize,
) -> [[f32; MAX_TSUMO]; MAX_TILES_LEFT + 1] {
    let mut table = [[0.0f32; MAX_TSUMO]; MAX_TILES_LEFT + 1];
    let max_i = n_left_tiles.min(MAX_TILES_LEFT);
    for (i, row) in table.iter_mut().enumerate().take(max_i + 1) {
        row[0] = 1.0;
        for j in 0..(MAX_TSUMO - 1).min(max_i - i) {
            let denom = n_left_tiles.saturating_sub(j);
            if denom == 0 {
                break;
            }
            row[j + 1] = row[j] * (n_left_tiles - i - j) as f32 / denom as f32;
        }
    }
    table
}

fn compare_goal_candidates(l: &GoalCandidate, r: &GoalCandidate, standard_ev: bool) -> Ordering {
    let (lv, rv) = if standard_ev {
        (l.exp_points, r.exp_points)
    } else {
        (l.goal_prob, r.goal_prob)
    };
    let eps = if standard_ev { 0.5 } else { PROB_EPS };
    if (lv - rv).abs() > eps {
        return lv.total_cmp(&rv);
    }
    if (l.win_prob - r.win_prob).abs() > PROB_EPS {
        return l.win_prob.total_cmp(&r.win_prob);
    }
    if (l.tenpai_prob - r.tenpai_prob).abs() > PROB_EPS {
        return l.tenpai_prob.total_cmp(&r.tenpai_prob);
    }
    match r.shanten_after.cmp(&l.shanten_after) {
        Ordering::Equal => match l.num_required_tiles.cmp(&r.num_required_tiles) {
            Ordering::Equal => l.tile.cmp_discard_priority(r.tile),
            ord => ord,
        },
        ord => ord,
    }
}

pub fn calc_goal(
    input: &GoalCalcInput<'_>,
    init_state: InitState,
    can_discard: bool,
    tsumos_left: u8,
) -> GoalCalcOutput {
    let max_tsumo = tsumos_left.clamp(1, 17) as usize;
    let state = State::from(init_state);
    let non_chi_meld_count = input.pons.len() + input.minkans.len() + input.ankans.len();

    if input.objective == GoalObjective::RiichiIppatsuProb && (!input.is_menzen || !input.can_riichi)
    {
        let cur_shanten = shanten::calc_all(&state.tehai, input.tehai_len_div3);
        return GoalCalcOutput {
            cur_shanten,
            usable: false,
            best_ittsu_suit: -1,
            candidates: Vec::new(),
        };
    }

    if input.objective == GoalObjective::FullStraightProb {
        let suits: Vec<usize> = if (0..3).contains(&input.ittsu_suit) {
            vec![input.ittsu_suit as usize]
        } else {
            (0..3).collect()
        };

        let mut best_shanten: Option<i8> = None;
        let mut best_ittsu_suit: i8 = -1;
        let mut merged: Vec<GoalCandidate> = Vec::new();

        for suit in suits {
            let Some(cur_s) = calc_ittsu_shanten(
                &state.tehai,
                &state.tiles_in_wall,
                input.chis,
                non_chi_meld_count,
                suit,
            ) else {
                continue;
            };
            if best_shanten.is_none_or(|b| cur_s < b) {
                best_shanten = Some(cur_s);
            }
            if cur_s > SHANTEN_THRES {
                continue;
            }
            let out = run_goal_for_suit(
                input,
                state.clone(),
                can_discard,
                max_tsumo,
                cur_s,
                suit,
                non_chi_meld_count,
            );
            if !out.usable {
                continue;
            }
            if can_discard {
                for cand in out.candidates {
                    if let Some(existing) = merged.iter_mut().find(|c| c.tile == cand.tile) {
                        if compare_goal_candidates(&cand, existing, false).is_gt() {
                            *existing = cand;
                        }
                    } else {
                        merged.push(cand);
                    }
                }
            } else if let Some(cand) = out.candidates.into_iter().next() {
                if merged.is_empty() || compare_goal_candidates(&cand, &merged[0], false).is_gt() {
                    best_ittsu_suit = suit as i8;
                    merged.clear();
                    merged.push(cand);
                }
            }
        }

        if merged.is_empty() {
            return GoalCalcOutput {
                cur_shanten: best_shanten.unwrap_or(8),
                usable: false,
                best_ittsu_suit: -1,
                candidates: Vec::new(),
            };
        }

        merged.sort_by(|l, r| compare_goal_candidates(r, l, false));
        if can_discard {
            best_ittsu_suit = merged[0].ittsu_suit_used;
        }
        return GoalCalcOutput {
            cur_shanten: best_shanten.unwrap_or(merged[0].shanten_after),
            usable: true,
            best_ittsu_suit,
            candidates: merged,
        };
    }

    let cur_shanten = shanten::calc_all(&state.tehai, input.tehai_len_div3);
    if cur_shanten > SHANTEN_THRES {
        return GoalCalcOutput {
            cur_shanten,
            usable: false,
            best_ittsu_suit: -1,
            candidates: Vec::new(),
        };
    }

    run_goal_for_suit(
        input,
        state,
        can_discard,
        max_tsumo,
        cur_shanten,
        0,
        non_chi_meld_count,
    )
}

fn run_goal_for_suit(
    input: &GoalCalcInput<'_>,
    state: State,
    can_discard: bool,
    max_tsumo: usize,
    cur_shanten: i8,
    ittsu_suit: usize,
    non_chi_meld_count: usize,
) -> GoalCalcOutput {
    let n_left_tiles = state.sum_left_tiles() as usize;

    macro_rules! static_expand {
        ($($n:literal),*) => {
            match max_tsumo {
                $($n => {
                    let tsumo_prob_table = build_tsumo_prob_table(n_left_tiles);
                    let not_tsumo_prob_table = build_not_tsumo_prob_table(n_left_tiles);
                    let mut calc = GoalCalcState::<$n> {
                        sup: input,
                        state,
                        ittsu_suit,
                        non_chi_meld_count,
                        allow_tegawari: cur_shanten <= 1,
                        allow_shanten_down: cur_shanten <= 1,
                        tsumo_prob_table: &tsumo_prob_table,
                        not_tsumo_prob_table: &not_tsumo_prob_table,
                        discard_cache: Default::default(),
                        draw_cache: Default::default(),
                        draw_no_tegawari_cache: Default::default(),
                    };
                    calc.calc_root(can_discard, cur_shanten)
                },)*
                _ => unreachable!(),
            }
        }
    }

    static_expand!(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17)
}

struct GoalCalcState<'a, const MAX_TSUMO: usize> {
    sup: &'a GoalCalcInput<'a>,
    state: State,
    ittsu_suit: usize,
    non_chi_meld_count: usize,
    allow_tegawari: bool,
    allow_shanten_down: bool,

    tsumo_prob_table: &'a [[f32; MAX_TSUMO]; 4],
    not_tsumo_prob_table: &'a [[f32; MAX_TSUMO]; MAX_TILES_LEFT + 1],

    discard_cache: StateCache<MAX_TSUMO>,
    draw_cache: StateCache<MAX_TSUMO>,
    draw_no_tegawari_cache: StateCache<MAX_TSUMO>,
}

impl<const MAX_TSUMO: usize> GoalCalcState<'_, MAX_TSUMO> {
    #[inline]
    fn use_tegawari(&self) -> bool {
        self.allow_tegawari && self.state.n_extra_tsumo == 0
    }

    #[inline]
    fn ittsu_suit_used(&self) -> i8 {
        if self.sup.objective == GoalObjective::FullStraightProb {
            self.ittsu_suit as i8
        } else {
            -1
        }
    }

    fn calc_shanten_for(&self, tehai: &[u8; 34], tiles_in_wall: &[u8; 34]) -> Option<i8> {
        if self.sup.objective == GoalObjective::FullStraightProb {
            calc_ittsu_shanten(
                tehai,
                tiles_in_wall,
                self.sup.chis,
                self.non_chi_meld_count,
                self.ittsu_suit,
            )
        } else {
            Some(shanten::calc_all(tehai, self.sup.tehai_len_div3))
        }
    }

    fn get_discard_tiles(&self, shanten: i8) -> ArrayVec<[DiscardTile; 14]> {
        let mut discard_tiles = ArrayVec::default();
        let mut tehai = self.state.tehai;
        for tid in 0..34 {
            if tehai[tid] == 0 {
                continue;
            }
            tehai[tid] -= 1;
            let shanten_after = self.calc_shanten_for(&tehai, &self.state.tiles_in_wall);
            tehai[tid] += 1;

            let Some(sa) = shanten_after else {
                continue;
            };
            let shanten_diff = sa - shanten;

            let tile = match tid as u8 {
                tu8!(5m) if self.state.akas_in_hand[0] && tehai[tid] == 1 => t!(5mr),
                tu8!(5p) if self.state.akas_in_hand[1] && tehai[tid] == 1 => t!(5pr),
                tu8!(5s) if self.state.akas_in_hand[2] && tehai[tid] == 1 => t!(5sr),
                _ => must_tile!(tid),
            };
            discard_tiles.push(DiscardTile { tile, shanten_diff });
        }
        discard_tiles
    }

    fn get_draw_tiles(&self, shanten: i8) -> ArrayVec<[DrawTile; 37]> {
        let mut draw_tiles = ArrayVec::default();
        let mut tehai = self.state.tehai;
        let mut wall = self.state.tiles_in_wall;

        for (tid, &count) in self.state.tiles_in_wall.iter().enumerate() {
            if count == 0 {
                continue;
            }
            tehai[tid] += 1;
            wall[tid] -= 1;
            let shanten_after = self.calc_shanten_for(&tehai, &wall);
            tehai[tid] -= 1;
            wall[tid] += 1;

            let Some(sa) = shanten_after else {
                continue;
            };
            let shanten_diff = sa - shanten;

            let tile = must_tile!(tid);
            match (tid as u8, self.state.akas_in_wall) {
                (tu8!(5m), [true, _, _])
                | (tu8!(5p), [_, true, _])
                | (tu8!(5s), [_, _, true]) => {
                    if count >= 2 {
                        draw_tiles.push(DrawTile {
                            tile,
                            count: count - 1,
                            shanten_diff,
                        });
                    }
                    draw_tiles.push(DrawTile {
                        tile: tile.akaize(),
                        count: 1,
                        shanten_diff,
                    });
                }
                _ => draw_tiles.push(DrawTile {
                    tile,
                    count,
                    shanten_diff,
                }),
            }
        }
        draw_tiles
    }

    fn count_required_tiles(&self, shanten: i8) -> u8 {
        let mut tehai = self.state.tehai;
        let mut wall = self.state.tiles_in_wall;
        let mut total = 0u8;
        for (tid, &count) in self.state.tiles_in_wall.iter().enumerate() {
            if count == 0 {
                continue;
            }
            tehai[tid] += 1;
            wall[tid] -= 1;
            let improved = self
                .calc_shanten_for(&tehai, &wall)
                .is_some_and(|sa| sa < shanten);
            tehai[tid] -= 1;
            wall[tid] += 1;
            if improved {
                total = total.saturating_add(count);
            }
        }
        total
    }

    fn calc_root(&mut self, can_discard: bool, cur_shanten: i8) -> GoalCalcOutput {
        let mut candidates = if cur_shanten == -1 {
            if can_discard {
                self.analyze_agari_discard()
            } else {
                return GoalCalcOutput {
                    cur_shanten,
                    usable: false,
                    best_ittsu_suit: -1,
                    candidates: Vec::new(),
                };
            }
        } else if can_discard {
            self.analyze_discard(cur_shanten)
        } else {
            self.analyze_draw(cur_shanten)
        };

        let standard_ev = self.sup.objective == GoalObjective::StandardEV;
        candidates.sort_by(|l, r| compare_goal_candidates(r, l, standard_ev));

        GoalCalcOutput {
            cur_shanten,
            usable: !candidates.is_empty(),
            best_ittsu_suit: self.ittsu_suit_used(),
            candidates,
        }
    }

    fn analyze_agari_discard(&mut self) -> Vec<GoalCandidate> {
        let mut candidates = Vec::new();
        let tehai = self.state.tehai;
        for tid in 0..34 {
            if tehai[tid] == 0 {
                continue;
            }
            let tile = match tid as u8 {
                tu8!(5m) if self.state.akas_in_hand[0] && tehai[tid] == 1 => t!(5mr),
                tu8!(5p) if self.state.akas_in_hand[1] && tehai[tid] == 1 => t!(5pr),
                tu8!(5s) if self.state.akas_in_hand[2] && tehai[tid] == 1 => t!(5sr),
                _ => must_tile!(tid),
            };
            self.state.discard(tile);
            let sa_opt = self.calc_shanten_for(&self.state.tehai, &self.state.tiles_in_wall);
            if let Some(sa) = sa_opt
                && sa >= 0
                && sa <= SHANTEN_THRES
            {
                let mut cand = self.eval_after_discard(tile, sa, true);
                cand.shanten_after = sa;
                cand.shanten_down = true;
                candidates.push(cand);
            }
            self.state.undo_discard(tile);
        }
        candidates
    }

    fn analyze_discard(&mut self, shanten: i8) -> Vec<GoalCandidate> {
        let discard_tiles = self.get_discard_tiles(shanten);
        let mut candidates = Vec::with_capacity(discard_tiles.len());
        let allow_shanten_down = self.allow_shanten_down && shanten <= 1 && shanten < SHANTEN_THRES;

        for DiscardTile { tile, shanten_diff } in discard_tiles {
            if shanten_diff == 0 {
                self.state.discard(tile);
                let cand = self.eval_after_discard(tile, shanten, false);
                self.state.undo_discard(tile);
                candidates.push(cand);
            } else if allow_shanten_down && shanten_diff == 1 {
                self.state.discard(tile);
                self.state.n_extra_tsumo += 1;
                let num_req = self.count_required_tiles(shanten + 1);
                let values = self.draw(shanten + 1);
                self.state.n_extra_tsumo -= 1;
                self.state.undo_discard(tile);

                let gp = clamp_prob(values.goal_probs[0]);
                candidates.push(GoalCandidate {
                    tile,
                    shanten_after: shanten + 1,
                    shanten_down: true,
                    recommend_riichi: false,
                    goal_prob: gp,
                    goal_prob_riichi_now: 0.0,
                    goal_prob_dama_hold: gp,
                    win_prob: clamp_prob(values.win_probs[0]),
                    tenpai_prob: clamp_prob(values.tenpai_probs[0]),
                    exp_points: clamp_finite(values.exp_values[0]),
                    num_required_tiles: num_req,
                    ittsu_suit_used: self.ittsu_suit_used(),
                });
            }
        }
        candidates
    }

    fn analyze_draw(&mut self, shanten: i8) -> Vec<GoalCandidate> {
        vec![self.eval_after_discard(t!(?), shanten, false)]
    }

    fn eval_after_discard(
        &mut self,
        tile: Tile,
        shanten: i8,
        shanten_down: bool,
    ) -> GoalCandidate {
        let num_req = self.count_required_tiles(shanten);

        if shanten == 0 && self.sup.can_riichi && self.sup.objective != GoalObjective::StandardEV {
            let p_now_vals = if self.sup.objective == GoalObjective::RiichiIppatsuProb {
                let p_now = self.calc_ippatsu_now_probs(self.sup.is_furiten);
                Rc::new(Values {
                    tenpai_probs: [1.0; MAX_TSUMO],
                    win_probs: p_now,
                    goal_probs: p_now,
                    exp_values: [0.0; MAX_TSUMO],
                })
            } else {
                self.draw_without_tegawari(0)
            };

            let goal_prob_riichi_now = clamp_prob(p_now_vals.goal_probs[0]);
            let p_hold = self.calc_dama_hold_probs(&p_now_vals.goal_probs);
            let goal_prob_dama_hold = clamp_prob(p_hold[0]);

            let margin = if self.sup.objective == GoalObjective::RiichiIppatsuProb {
                1.10
            } else {
                1.05
            };
            let recommend_riichi =
                goal_prob_riichi_now > 0.0 && goal_prob_dama_hold <= goal_prob_riichi_now * margin;
            let goal_prob = goal_prob_riichi_now.max(goal_prob_dama_hold);

            return GoalCandidate {
                tile,
                shanten_after: shanten,
                shanten_down,
                recommend_riichi,
                goal_prob,
                goal_prob_riichi_now,
                goal_prob_dama_hold,
                win_prob: clamp_prob(p_now_vals.win_probs[0]),
                tenpai_prob: 1.0,
                exp_points: clamp_finite(p_now_vals.exp_values[0]),
                num_required_tiles: num_req,
                ittsu_suit_used: self.ittsu_suit_used(),
            };
        }

        if self.sup.objective == GoalObjective::RiichiIppatsuProb && shanten == 0 {
            let p_now = self.calc_ippatsu_now_probs(self.sup.is_furiten);
            let gp = clamp_prob(p_now[0]);
            return GoalCandidate {
                tile,
                shanten_after: shanten,
                shanten_down,
                recommend_riichi: self.sup.can_riichi && gp > 0.0,
                goal_prob: gp,
                goal_prob_riichi_now: gp,
                goal_prob_dama_hold: 0.0,
                win_prob: gp,
                tenpai_prob: 1.0,
                exp_points: 0.0,
                num_required_tiles: num_req,
                ittsu_suit_used: self.ittsu_suit_used(),
            };
        }

        let values = self.draw(shanten);
        let tenpai_prob = if shanten == 0 {
            1.0
        } else {
            clamp_prob(values.tenpai_probs[0])
        };
        let win_prob = clamp_prob(values.win_probs[0]);
        let goal_prob = if self.sup.objective == GoalObjective::StandardEV {
            win_prob
        } else {
            clamp_prob(values.goal_probs[0])
        };
        let recommend_riichi = shanten == 0 && self.sup.is_menzen && self.sup.can_riichi;

        GoalCandidate {
            tile,
            shanten_after: shanten,
            shanten_down,
            recommend_riichi,
            goal_prob,
            goal_prob_riichi_now: if recommend_riichi { goal_prob } else { 0.0 },
            goal_prob_dama_hold: if recommend_riichi { 0.0 } else { goal_prob },
            win_prob,
            tenpai_prob,
            exp_points: clamp_finite(values.exp_values[0]),
            num_required_tiles: num_req,
            ittsu_suit_used: self.ittsu_suit_used(),
        }
    }

    fn calc_ippatsu_now_probs(&mut self, allow_ron_furiten_blocked: bool) -> [f32; MAX_TSUMO] {
        let mut p_now = [0.0f32; MAX_TSUMO];
        let mut w_live = 0u32;

        let assume_riichi = true;
        let additional_yakus = if self.sup.is_menzen && assume_riichi {
            2
        } else {
            return p_now;
        };

        for tid in 0..34 {
            let count = self.state.tiles_in_wall[tid];
            if count == 0 {
                continue;
            }
            let tile = must_tile!(tid);
            self.state.deal(tile);
            let doras = self
                .sup
                .dora_indicators
                .iter()
                .map(|ind| self.state.tehai[ind.next().as_usize()])
                .sum::<u8>()
                + self.state.akas_in_hand.iter().filter(|&&b| b).count() as u8
                + self.sup.num_doras_in_fuuro;
            let calc = AgariCalculator {
                tehai: &self.state.tehai,
                is_menzen: self.sup.is_menzen,
                chis: self.sup.chis,
                pons: self.sup.pons,
                minkans: self.sup.minkans,
                ankans: self.sup.ankans,
                bakaze: self.sup.bakaze,
                jikaze: self.sup.jikaze,
                winning_tile: tile.deaka().as_u8(),
                is_ron: false,
            };
            let valid = calc
                .eval_for_goal(additional_yakus, doras, self.sup.kuitan_enabled)
                .is_some_and(|info| {
                    matches!(info.agari, Agari::Yakuman(_))
                        || info.yaku_han.saturating_add(additional_yakus) >= self.sup.min_han
                });
            self.state.undo_deal(tile);

            if valid {
                w_live += count as u32;
            }
        }

        let total_left = self.state.sum_left_tiles() as f32;
        if total_left <= 0.0 || w_live == 0 {
            return p_now;
        }

        for (i, slot) in p_now.iter_mut().enumerate() {
            let l = (total_left - i as f32).max(1.0);
            let p_tsumo = (w_live as f32 / l).clamp(0.0, 1.0);
            *slot = if allow_ron_furiten_blocked {
                p_tsumo
            } else {
                let p_opp = (0.55 * p_tsumo).clamp(0.0, 1.0);
                (1.0 - (1.0 - p_tsumo) * (1.0 - p_opp).powi(3)).clamp(0.0, 1.0)
            };
        }
        p_now
    }

    fn calc_dama_hold_probs(&mut self, p_now: &[f32; MAX_TSUMO]) -> [f32; MAX_TSUMO] {
        let mut p_hold = [0.0f32; MAX_TSUMO];
        if MAX_TSUMO <= 1 {
            return p_hold;
        }
        let draw_tiles = self.get_draw_tiles(0);
        let sum_left_tiles = self.state.sum_left_tiles() as f32;
        if sum_left_tiles <= 0.0 {
            return p_hold;
        }

        let mut tegawari_terms: Vec<(f32, [f32; MAX_TSUMO])> = Vec::new();
        let mut dama_win_hits: Vec<(f32, [f32; 4])> = Vec::new();
        let mut handled_count = 0.0f32;

        for &DrawTile {
            tile,
            count,
            shanten_diff,
        } in &draw_tiles
        {
            let prob = count as f32 / sum_left_tiles;
            if shanten_diff == 0 {
                self.state.deal(tile);
                self.state.n_extra_tsumo += 1;
                let next_vals = self.discard(0);
                self.state.n_extra_tsumo -= 1;
                self.state.undo_deal(tile);
                tegawari_terms.push((prob, next_vals.goal_probs));
                handled_count += count as f32;
            } else if shanten_diff == -1 {
                if self.sup.objective == GoalObjective::RiichiIppatsuProb {
                    handled_count += count as f32;
                } else {
                    self.state.deal(tile);
                    let terms = self.get_win_terminal_values(tile, false);
                    self.state.undo_deal(tile);
                    let hits = [
                        if terms[0].valid {
                            terms[0].goal_prob
                        } else {
                            0.0
                        },
                        if terms[1].valid {
                            terms[1].goal_prob
                        } else {
                            0.0
                        },
                        if terms[2].valid {
                            terms[2].goal_prob
                        } else {
                            0.0
                        },
                        if terms[3].valid {
                            terms[3].goal_prob
                        } else {
                            0.0
                        },
                    ];
                    dama_win_hits.push((prob, hits));
                    handled_count += count as f32;
                }
            }
        }

        let p_stay = ((sum_left_tiles - handled_count) / sum_left_tiles).clamp(0.0, 1.0);

        for i in (0..MAX_TSUMO - 1).rev() {
            let cont = p_now[i + 1].max(p_hold[i + 1]);
            let mut val = p_stay * cont;
            for (prob, next_gp) in &tegawari_terms {
                val += prob * next_gp[i + 1];
            }
            for (prob, hits) in &dama_win_hits {
                let haitei = if self.sup.haitei_ok && i + 1 == MAX_TSUMO - 1 {
                    1
                } else {
                    0
                };
                let hit = hits[haitei];
                if hit > 0.0 {
                    val += prob * hit;
                } else {
                    val += prob * cont;
                }
            }
            p_hold[i] = val.clamp(0.0, 1.0);
        }

        p_hold
    }

    fn draw(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        if shanten == 0 && self.sup.objective == GoalObjective::RiichiIppatsuProb {
            let p_now = self.calc_ippatsu_now_probs(self.sup.is_furiten);
            return Rc::new(Values {
                tenpai_probs: [1.0; MAX_TSUMO],
                win_probs: p_now,
                goal_probs: p_now,
                exp_values: [0.0; MAX_TSUMO],
            });
        }
        if shanten <= 1 && self.use_tegawari() {
            self.draw_with_tegawari(shanten)
        } else {
            self.draw_without_tegawari(shanten)
        }
    }

    fn draw_with_tegawari(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        if let Some(cached) = self.draw_cache[shanten as usize].get(&self.state) {
            return Rc::clone(cached);
        }
        let values = self.draw_with_tegawari_slow(shanten);
        self.draw_cache[shanten as usize].insert(self.state.clone(), Rc::clone(&values));
        values
    }

    fn draw_with_tegawari_slow(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        let mut tenpai_probs = [0.0f32; MAX_TSUMO];
        let mut win_probs = [0.0f32; MAX_TSUMO];
        let mut goal_probs = [0.0f32; MAX_TSUMO];
        let mut exp_values = [0.0f32; MAX_TSUMO];

        let draw_tiles = self.get_draw_tiles(shanten);
        let sum_left_tiles = self.state.sum_left_tiles() as f32;
        if sum_left_tiles <= 0.0 {
            return Rc::new(Values {
                tenpai_probs,
                win_probs,
                goal_probs,
                exp_values,
            });
        }

        let assume_riichi = self.sup.is_menzen && self.sup.can_riichi;

        for &DrawTile {
            tile,
            count,
            shanten_diff,
        } in &draw_tiles
        {
            if shanten_diff != -1 {
                continue;
            }
            self.state.deal(tile);
            let scores_or_values = if shanten > 0 {
                ScoresOrValues::Values(self.discard(shanten - 1))
            } else {
                let terms = self.get_win_terminal_values(tile, assume_riichi);
                if !terms.iter().any(|t| t.valid) {
                    self.state.undo_deal(tile);
                    continue;
                }
                ScoresOrValues::Scores(terms)
            };
            self.state.undo_deal(tile);

            let tsumo_prob = count as f32 / sum_left_tiles;
            for i in 0..MAX_TSUMO {
                match &scores_or_values {
                    ScoresOrValues::Scores(terms) => {
                        let win_double_riichi =
                            assume_riichi && self.sup.double_riichi_ok && i == 0;
                        let win_ippatsu = assume_riichi;
                        let win_haitei = self.sup.haitei_ok && i == MAX_TSUMO - 1;
                        let han_plus = (win_double_riichi as usize
                            + win_ippatsu as usize
                            + win_haitei as usize)
                            .min(3);
                        let term = terms[han_plus];
                        if term.valid {
                            win_probs[i] += tsumo_prob;
                            goal_probs[i] += tsumo_prob * term.goal_prob;
                            exp_values[i] += tsumo_prob * term.exp_points;
                        }
                    }
                    ScoresOrValues::Values(next_values) => {
                        if shanten == 1 {
                            tenpai_probs[i] += tsumo_prob;
                            if self.sup.objective == GoalObjective::RiichiIppatsuProb {
                                win_probs[i] += tsumo_prob * next_values.win_probs[i];
                                goal_probs[i] += tsumo_prob * next_values.goal_probs[i];
                                continue;
                            }
                        }
                        if i < MAX_TSUMO - 1 {
                            if shanten > 1 {
                                tenpai_probs[i] += tsumo_prob * next_values.tenpai_probs[i + 1];
                            }
                            win_probs[i] += tsumo_prob * next_values.win_probs[i + 1];
                            goal_probs[i] += tsumo_prob * next_values.goal_probs[i + 1];
                            exp_values[i] += tsumo_prob * next_values.exp_values[i + 1];
                        }
                    }
                }
            }
        }

        for DrawTile {
            tile,
            count,
            shanten_diff,
        } in draw_tiles
        {
            if shanten_diff != 0 {
                continue;
            }
            self.state.deal(tile);
            self.state.n_extra_tsumo += 1;
            let next_values = self.discard(shanten);
            self.state.n_extra_tsumo -= 1;
            self.state.undo_deal(tile);

            let tsumo_prob = count as f32 / sum_left_tiles;
            for i in 0..MAX_TSUMO.saturating_sub(1) {
                tenpai_probs[i] += tsumo_prob * next_values.tenpai_probs[i + 1];
                win_probs[i] += tsumo_prob * next_values.win_probs[i + 1];
                goal_probs[i] += tsumo_prob * next_values.goal_probs[i + 1];
                exp_values[i] += tsumo_prob * next_values.exp_values[i + 1];
            }
        }

        Rc::new(Values {
            tenpai_probs,
            win_probs,
            goal_probs,
            exp_values,
        })
    }

    fn draw_without_tegawari(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        if let Some(cached) = self.draw_no_tegawari_cache[shanten as usize].get(&self.state) {
            return Rc::clone(cached);
        }
        let values = self.draw_without_tegawari_slow(shanten);
        self.draw_no_tegawari_cache[shanten as usize].insert(self.state.clone(), Rc::clone(&values));
        values
    }

    fn draw_without_tegawari_slow(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        let mut tenpai_probs = [0.0f32; MAX_TSUMO];
        let mut win_probs = [0.0f32; MAX_TSUMO];
        let mut goal_probs = [0.0f32; MAX_TSUMO];
        let mut exp_values = [0.0f32; MAX_TSUMO];

        let draw_tiles = self.get_draw_tiles(shanten);
        let sum_required_tiles: usize = draw_tiles
            .iter()
            .filter(|d| d.shanten_diff == -1)
            .map(|d| d.count as usize)
            .sum();
        let not_tsumo_probs = &self.not_tsumo_prob_table[sum_required_tiles.min(MAX_TILES_LEFT)];
        let assume_riichi = self.sup.is_menzen && self.sup.can_riichi;

        for DrawTile {
            tile,
            count,
            shanten_diff,
        } in draw_tiles
        {
            if shanten_diff != -1 || count == 0 {
                continue;
            }
            self.state.deal(tile);
            let scores_or_values = if shanten > 0 {
                ScoresOrValues::Values(self.discard(shanten - 1))
            } else {
                let terms = self.get_win_terminal_values(tile, assume_riichi);
                if !terms.iter().any(|t| t.valid) {
                    self.state.undo_deal(tile);
                    continue;
                }
                ScoresOrValues::Scores(terms)
            };
            self.state.undo_deal(tile);

            let tsumo_probs = &self.tsumo_prob_table[(count as usize - 1).min(3)];
            for i in 0..MAX_TSUMO {
                let m = not_tsumo_probs[i];
                if m == 0.0 {
                    break;
                }
                for j in i..MAX_TSUMO {
                    let n = not_tsumo_probs[j];
                    if n == 0.0 {
                        break;
                    }
                    let prob = tsumo_probs[j] * n / m;
                    match &scores_or_values {
                        ScoresOrValues::Scores(terms) => {
                            let win_double_riichi =
                                assume_riichi && self.sup.double_riichi_ok && i == 0;
                            let win_ippatsu = assume_riichi && j == i;
                            let win_haitei = self.sup.haitei_ok && j == MAX_TSUMO - 1;
                            let han_plus = (win_double_riichi as usize
                                + win_ippatsu as usize
                                + win_haitei as usize)
                                .min(3);
                            let term = terms[han_plus];
                            if term.valid {
                                win_probs[i] += prob;
                                goal_probs[i] += prob * term.goal_prob;
                                exp_values[i] += prob * term.exp_points;
                            }
                        }
                        ScoresOrValues::Values(next_values) => {
                            if shanten == 1 {
                                tenpai_probs[i] += prob;
                                if self.sup.objective == GoalObjective::RiichiIppatsuProb {
                                    win_probs[i] += prob * next_values.win_probs[j];
                                    goal_probs[i] += prob * next_values.goal_probs[j];
                                    continue;
                                }
                            }
                            if j < MAX_TSUMO - 1 {
                                if shanten > 1 {
                                    tenpai_probs[i] += prob * next_values.tenpai_probs[j + 1];
                                }
                                win_probs[i] += prob * next_values.win_probs[j + 1];
                                goal_probs[i] += prob * next_values.goal_probs[j + 1];
                                exp_values[i] += prob * next_values.exp_values[j + 1];
                            }
                        }
                    }
                }
            }
        }

        Rc::new(Values {
            tenpai_probs,
            win_probs,
            goal_probs,
            exp_values,
        })
    }

    fn discard(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        if let Some(cached) = self.discard_cache[shanten as usize].get(&self.state) {
            return Rc::clone(cached);
        }
        let values = self.discard_slow(shanten);
        self.discard_cache[shanten as usize].insert(self.state.clone(), Rc::clone(&values));
        values
    }

    fn discard_slow(&mut self, shanten: i8) -> Rc<Values<MAX_TSUMO>> {
        let discard_tiles = self.get_discard_tiles(shanten);
        let allow_shanten_down =
            self.allow_shanten_down && shanten <= 1 && self.state.n_extra_tsumo == 0 && shanten < SHANTEN_THRES;
        let standard_ev = self.sup.objective == GoalObjective::StandardEV;
        let eps = if standard_ev { 0.5 } else { PROB_EPS };

        let mut max_tenpai_probs = [0.0f32; MAX_TSUMO];
        let mut max_win_probs = [0.0f32; MAX_TSUMO];
        let mut max_goal_probs = [0.0f32; MAX_TSUMO];
        let mut max_exp_values = [0.0f32; MAX_TSUMO];
        let mut max_tiles = [t!(?); MAX_TSUMO];
        let mut has_best = [false; MAX_TSUMO];

        for DiscardTile { tile, shanten_diff } in discard_tiles {
            let values = if shanten_diff == 0 {
                self.state.discard(tile);
                let v = if shanten == 0 && self.sup.objective == GoalObjective::RiichiIppatsuProb {
                    let p_now = self.calc_ippatsu_now_probs(self.sup.is_furiten);
                    Rc::new(Values {
                        tenpai_probs: [1.0; MAX_TSUMO],
                        win_probs: p_now,
                        goal_probs: p_now,
                        exp_values: [0.0; MAX_TSUMO],
                    })
                } else {
                    self.draw(shanten)
                };
                self.state.undo_discard(tile);
                v
            } else if allow_shanten_down && shanten_diff == 1 {
                self.state.discard(tile);
                self.state.n_extra_tsumo += 1;
                let v = self.draw(shanten + 1);
                self.state.n_extra_tsumo -= 1;
                self.state.undo_discard(tile);
                v
            } else {
                continue;
            };

            for i in 0..MAX_TSUMO {
                let primary = if standard_ev {
                    values.exp_values[i]
                } else {
                    values.goal_probs[i]
                };
                let cur_primary = if standard_ev {
                    max_exp_values[i]
                } else {
                    max_goal_probs[i]
                };
                let better = if !has_best[i] {
                    true
                } else if (primary - cur_primary).abs() > eps {
                    primary > cur_primary
                } else if (values.win_probs[i] - max_win_probs[i]).abs() > PROB_EPS {
                    values.win_probs[i] > max_win_probs[i]
                } else if (values.tenpai_probs[i] - max_tenpai_probs[i]).abs() > PROB_EPS {
                    values.tenpai_probs[i] > max_tenpai_probs[i]
                } else {
                    tile.cmp_discard_priority(max_tiles[i]).is_gt()
                };

                if better {
                    has_best[i] = true;
                    max_tenpai_probs[i] = values.tenpai_probs[i];
                    max_win_probs[i] = values.win_probs[i];
                    max_goal_probs[i] = values.goal_probs[i];
                    max_exp_values[i] = values.exp_values[i];
                    max_tiles[i] = tile;
                }
            }
        }

        Rc::new(Values {
            tenpai_probs: max_tenpai_probs,
            win_probs: max_win_probs,
            goal_probs: max_goal_probs,
            exp_values: max_exp_values,
        })
    }

    fn get_win_terminal_values(&self, win_tile: Tile, assume_riichi: bool) -> [WinTerminal; 4] {
        let mut out = [WinTerminal::default(); 4];
        let additional_yakus = match (self.sup.is_menzen, assume_riichi) {
            (true, true) => 2,
            (true, false) => 1,
            (false, _) => 0,
        };
        let num_doras = self
            .sup
            .dora_indicators
            .iter()
            .map(|ind| self.state.tehai[ind.next().as_usize()])
            .sum::<u8>()
            + self.state.akas_in_hand.iter().filter(|&&b| b).count() as u8
            + self.sup.num_doras_in_fuuro;

        let calc = AgariCalculator {
            tehai: &self.state.tehai,
            is_menzen: self.sup.is_menzen,
            chis: self.sup.chis,
            pons: self.sup.pons,
            minkans: self.sup.minkans,
            ankans: self.sup.ankans,
            bakaze: self.sup.bakaze,
            jikaze: self.sup.jikaze,
            winning_tile: win_tile.deaka().as_u8(),
            is_ron: false,
        };

        let Some(info) = calc.eval_for_goal(additional_yakus, num_doras, self.sup.kuitan_enabled)
        else {
            return out;
        };

        let is_oya = self.sup.jikaze == tu8!(E);
        match info.agari {
            Agari::Yakuman(n) => {
                let pts = Agari::Yakuman(n).point(is_oya).tsumo_total(is_oya) as f32;
                let gp = match self.sup.objective {
                    GoalObjective::ManganProb
                    | GoalObjective::HanemanProb
                    | GoalObjective::StandardEV => 1.0,
                    GoalObjective::FullStraightProb => {
                        if info.has_ittsuu {
                            1.0
                        } else {
                            0.0
                        }
                    }
                    GoalObjective::RiichiIppatsuProb => 0.0,
                };
                out.fill(WinTerminal {
                    valid: true,
                    goal_prob: gp,
                    exp_points: pts,
                });
                return out;
            }
            Agari::Normal { fu, han } => {
                let mut exact_ura = [0.0f32; 5];
                let use_exact_ura =
                    assume_riichi && self.sup.is_menzen && self.sup.dora_indicators.len() == 1;
                let use_table_ura =
                    assume_riichi && self.sup.is_menzen && self.sup.dora_indicators.len() > 1;

                if use_exact_ura {
                    let mut n_indicators = [0u32; 5];
                    let mut sum_indicators = 0u32;
                    for (tid, &count) in self.state.tehai.iter().enumerate() {
                        if count == 0 {
                            continue;
                        }
                        let t = must_tile!(tid);
                        let ind_count = self.state.tiles_in_wall[t.prev().as_usize()] as u32;
                        n_indicators[count.min(4) as usize] += ind_count;
                        sum_indicators += ind_count;
                    }
                    let n_left = self.state.sum_left_tiles() as u32;
                    if n_left == 0 {
                        exact_ura[0] = 1.0;
                    } else {
                        exact_ura[0] = n_left.saturating_sub(sum_indicators) as f32 / n_left as f32;
                        for j in 1..5 {
                            exact_ura[j] = n_indicators[j] as f32 / n_left as f32;
                        }
                    }
                }

                for (han_plus, slot) in out.iter_mut().enumerate() {
                    let valid = info
                        .yaku_han
                        .saturating_add(additional_yakus)
                        .saturating_add(han_plus as u8)
                        >= self.sup.min_han;
                    if !valid {
                        continue;
                    }

                    let mut gp = 0.0f32;
                    let mut pts = 0.0f32;

                    let ura_slice: &[f32] = if use_exact_ura {
                        &exact_ura
                    } else if use_table_ura {
                        &URADORA_PROB_TABLE[(self.sup.dora_indicators.len() - 1).min(4)]
                    } else {
                        &[1.0]
                    };

                    for (j, &p) in ura_slice.iter().enumerate() {
                        if p == 0.0 {
                            continue;
                        }
                        let total_han = han.saturating_add(han_plus as u8).saturating_add(j as u8);
                        pts += safe_tsumo_total(is_oya, fu, total_han) * p;
                        match self.sup.objective {
                            GoalObjective::ManganProb => {
                                if is_mangan_plus(fu, total_han) {
                                    gp += p;
                                }
                            }
                            GoalObjective::HanemanProb => {
                                if is_haneman_plus(total_han) {
                                    gp += p;
                                }
                            }
                            GoalObjective::FullStraightProb => {
                                if info.has_ittsuu {
                                    gp += p;
                                }
                            }
                            GoalObjective::StandardEV => gp += p,
                            GoalObjective::RiichiIppatsuProb => (),
                        }
                    }

                    *slot = WinTerminal {
                        valid: true,
                        goal_prob: clamp_prob(gp),
                        exp_points: clamp_finite(pts),
                    };
                }
            }
        }

        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hand::hand;
    use std::time::Instant;

    fn make_init(hand_str: &str, dora_inds: &[Tile]) -> InitState {
        let tehai = hand(hand_str).unwrap();
        let mut tiles_seen = tehai;
        for ind in dora_inds {
            let idx = ind.deaka().as_usize();
            if tiles_seen[idx] < 4 {
                tiles_seen[idx] += 1;
            }
        }
        InitState {
            tehai,
            akas_in_hand: [false; 3],
            tiles_seen,
            akas_seen: [false; 3],
        }
    }

    #[test]
    fn test_calc_ittsu_shanten_basic_and_dead() {
        let tehai = hand("12345678m 123p 55z").unwrap();
        let mut wall = [4u8; 34];
        for i in 0..34 {
            wall[i] = 4 - tehai[i];
        }
        assert_eq!(calc_ittsu_shanten(&tehai, &wall, &[], 0, 0), Some(0));

        // Kill all 9m
        wall[tu8!(9m) as usize] = 0;
        assert_eq!(calc_ittsu_shanten(&tehai, &wall, &[], 0, 0), None);
    }

    #[test]
    fn test_calc_ittsu_shanten_open_melds() {
        let tehai = hand("45678m 123p 55z").unwrap();
        let mut wall = [4u8; 34];
        for i in 0..34 {
            wall[i] = 4 - tehai[i];
        }
        // Aligned 123m chi -> tenpai on 9m
        assert_eq!(
            calc_ittsu_shanten(&tehai, &wall, &[tu8!(1m)], 0, 0),
            Some(0)
        );
        // Misaligned 234m chi + open pon -> too many non-ittsu melds
        assert_eq!(
            calc_ittsu_shanten(&tehai, &wall, &[tu8!(2m)], 1, 0),
            None
        );
    }

    #[test]
    fn test_mangan_prob_closed_4han_riichi() {
        let dora = t![P,];
        // Closed 123m 456p 789s 22z + 45p wait (3-6p), riichi+tsumo+pinfu/dora pushes to mangan+
        let init = make_init("123m 456p 22z 789s 45p", &dora);
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::ManganProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        let out = calc_goal(&input, init, false, 10);
        assert!(out.usable);
        assert_eq!(out.cur_shanten, 0);
        let c = &out.candidates[0];
        assert!(c.goal_prob > 0.0);
        assert!(c.goal_prob <= 1.0);
    }

    #[test]
    fn test_haneman_prob_closed_5han_riichi() {
        // 3 doras via F indicator (C is dora) -> 333z (CCC) + 23456m 456p 55s -> 5+ han
        let dora = t![F,];
        let init = make_init("23456m 456p 55s 777z", &dora);
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::HanemanProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        let out = calc_goal(&input, init, false, 10);
        assert!(out.usable);
        assert_eq!(out.cur_shanten, 0);
        assert!(out.candidates[0].goal_prob > 0.0);
    }

    #[test]
    fn test_full_straight_auto_suit() {
        let dora = t![P,];
        let init = make_init("12345678m 123p 55z 9s", &dora);
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::FullStraightProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        let out = calc_goal(&input, init, true, 12);
        assert!(out.usable);
        assert_eq!(out.best_ittsu_suit, 0);
        assert_eq!(out.candidates[0].tile, t!(9s));
        assert!(out.candidates[0].goal_prob > 0.0);
    }

    #[test]
    fn test_riichi_ippatsu_wide_ryanmen_recommends_riichi() {
        let dora = t![P,];
        // Wide 2-5m ryanmen wait (8 live tiles)
        let init = make_init("34m 456p 789p 234s 55s", &dora);
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::RiichiIppatsuProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        let out = calc_goal(&input, init, false, 10);
        assert!(out.usable);
        let c = &out.candidates[0];
        assert!(c.recommend_riichi);
        assert!(c.goal_prob_riichi_now > 0.0);
    }

    #[test]
    fn test_shanten_4_unusable() {
        let dora = t![P,];
        let init = make_init("1m 4m 7m 1p 4p 7p 1s 4s 7s 1z 2z 3z 4z", &dora);
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::ManganProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        let out = calc_goal(&input, init, false, 12);
        assert!(!out.usable);
        assert!(out.cur_shanten >= 4);
    }

    #[test]
    fn test_agari_hand_discard_declining_subgoal() {
        let dora = t![P,];
        // Complete 14-tile hand
        let init = make_init("123m 456m 789p 234s 55s", &dora);
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::ManganProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        let out = calc_goal(&input, init, true, 10);
        assert_eq!(out.cur_shanten, -1);
        assert!(out.usable);
        assert!(!out.candidates.is_empty());
        assert!(out.candidates.iter().all(|c| c.shanten_down));
    }

    #[test]
    fn test_latency_0_to_3_shanten() {
        shanten::ensure_init();
        let dora = t![P,];
        let hands = [
            "123m 456p 789s 23s 55s 9m",        // 0-shanten (14 tiles)
            "123m 45p 789s 23s 55s 9m 1z",      // 1-shanten (14 tiles)
            "123m 45p 78s 24s 55s 9m 1z 2z",    // 2-shanten (14 tiles)
            "12m 46p 79s 24s 55s 9m 1z 2z 3z",  // 3-shanten (14 tiles)
        ];
        let input = GoalCalcInput {
            tehai_len_div3: 4,
            chis: &[],
            pons: &[],
            minkans: &[],
            ankans: &[],
            dora_indicators: &dora,
            bakaze: tu8!(E),
            jikaze: tu8!(S),
            is_menzen: true,
            can_riichi: true,
            is_furiten: false,
            kuitan_enabled: true,
            min_han: 1,
            num_doras_in_fuuro: 0,
            objective: GoalObjective::ManganProb,
            ittsu_suit: -1,
            double_riichi_ok: false,
            haitei_ok: false,
        };
        for h in hands {
            let init = make_init(h, &dora);
            assert_eq!(init.tehai.iter().sum::<u8>(), 14);
            let t0 = Instant::now();
            let out = calc_goal(&input, init, true, 14);
            let ms = t0.elapsed().as_secs_f64() * 1000.0;
            println!("shanten={} usable={} elapsed={ms:.2}ms", out.cur_shanten, out.usable);
            #[cfg(not(debug_assertions))]
            assert!(ms < 100.0, "too slow for shanten {}: {ms:.2}ms", out.cur_shanten);
        }
    }
}
