#![allow(dead_code)]

mod algo;
mod array;
mod chi_type;
mod consts;
mod hand;
mod macros;
mod mjai;
mod rankings;
mod state;
mod tile;
mod vec_ops;

use std::ffi::{CStr, c_char};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::ptr;
use std::slice;

use crate::algo::sp::{GoalCalcInput, GoalObjective, InitState, calc_goal};
use crate::consts::{ACTION_SPACE, obs_shape};
use crate::mjai::Event;
use crate::state::PlayerState;
use crate::tile::Tile;

const OBS_V4_SHAPE: (usize, usize) = obs_shape(4);
const OBS_V4_LEN: usize = OBS_V4_SHAPE.0 * OBS_V4_SHAPE.1; // 1012 * 34 = 34408
const MASK_LEN: usize = ACTION_SPACE; // 46

pub struct MortalStateHandle {
    inner: PlayerState,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct MortalCans {
    pub can_discard: u8,
    pub can_chi_low: u8,
    pub can_chi_mid: u8,
    pub can_chi_high: u8,
    pub can_pon: u8,
    pub can_daiminkan: u8,
    pub can_kakan: u8,
    pub can_ankan: u8,
    pub can_riichi: u8,
    pub can_tsumo_agari: u8,
    pub can_ron_agari: u8,
    pub can_ryukyoku: u8,
    pub target_actor: u8,
    pub num_kan_candidates: u8,
    pub last_kawa_tile: u8,
    pub is_riichi_declared: u8,
}

fn write_cstr(msg: &str, out_buf: *mut c_char, out_cap: usize) -> usize {
    if out_buf.is_null() || out_cap == 0 {
        return 0;
    }
    let bytes = msg.as_bytes();
    let max_copy = out_cap.saturating_sub(1).min(bytes.len());
    unsafe {
        let dst = slice::from_raw_parts_mut(out_buf.cast::<u8>(), out_cap);
        for i in 0..max_copy {
            let b = bytes[i];
            dst[i] = if b == 0 { b' ' } else { b };
        }
        dst[max_copy] = 0;
    }
    max_copy
}

fn panic_payload_to_string(payload: Box<dyn std::any::Any + Send>) -> String {
    if let Some(s) = payload.downcast_ref::<&str>() {
        (*s).to_owned()
    } else if let Some(s) = payload.downcast_ref::<String>() {
        s.clone()
    } else {
        "panic in mortal_bridge".to_owned()
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_create(player_id: u8) -> *mut MortalStateHandle {
    if player_id > 3 {
        return ptr::null_mut();
    }
    match catch_unwind(|| Box::into_raw(Box::new(MortalStateHandle { inner: PlayerState::new(player_id) }))) {
        Ok(ptr) => ptr,
        Err(_) => ptr::null_mut(),
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_clone(handle: *const MortalStateHandle) -> *mut MortalStateHandle {
    if handle.is_null() {
        return ptr::null_mut();
    }
    match catch_unwind(AssertUnwindSafe(|| {
        let state = unsafe { &(*handle).inner };
        Box::into_raw(Box::new(MortalStateHandle { inner: state.clone() }))
    })) {
        Ok(ptr) => ptr,
        Err(_) => ptr::null_mut(),
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_destroy(handle: *mut MortalStateHandle) {
    if handle.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        drop(Box::from_raw(handle));
    }));
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_update(
    handle: *mut MortalStateHandle,
    mjai_json: *const c_char,
    err_buf: *mut c_char,
    err_cap: usize,
) -> i32 {
    if handle.is_null() {
        write_cstr("null handle", err_buf, err_cap);
        return -1;
    }
    if mjai_json.is_null() {
        write_cstr("null mjai_json", err_buf, err_cap);
        return -1;
    }

    let result = catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        let json_str = unsafe { CStr::from_ptr(mjai_json) }
            .to_str()
            .map_err(|e| format!("invalid utf-8 in mjai_json: {e}"))?;
        let event: Event = serde_json::from_str(json_str)
            .map_err(|e| format!("failed to parse mjai json: {e}"))?;
        let state = unsafe { &mut (*handle).inner };
        state
            .update(&event)
            .map_err(|e| format!("failed to update state: {e:#}"))?;
        Ok(())
    }));

    match result {
        Ok(Ok(())) => 0,
        Ok(Err(msg)) => {
            write_cstr(&msg, err_buf, err_cap);
            -1
        }
        Err(payload) => {
            write_cstr(&panic_payload_to_string(payload), err_buf, err_cap);
            -1
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_can_act(handle: *const MortalStateHandle) -> i32 {
    if handle.is_null() {
        return -1;
    }
    match catch_unwind(AssertUnwindSafe(|| {
        let state = unsafe { &(*handle).inner };
        i32::from(state.last_cans().can_act())
    })) {
        Ok(v) => v,
        Err(_) => -1,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_get_cans(
    handle: *const MortalStateHandle,
    out_cans: *mut MortalCans,
) -> i32 {
    if handle.is_null() || out_cans.is_null() {
        return -1;
    }
    match catch_unwind(AssertUnwindSafe(|| {
        let state = unsafe { &(*handle).inner };
        let cans = state.last_cans();
        let num_kan_candidates = (state.ankan_candidates().len() + state.kakan_candidates().len()).min(255) as u8;
        let last_kawa_tile = state.last_kawa_tile().map(|t| t.as_u8()).unwrap_or(37);
        let out = MortalCans {
            can_discard: cans.can_discard as u8,
            can_chi_low: cans.can_chi_low as u8,
            can_chi_mid: cans.can_chi_mid as u8,
            can_chi_high: cans.can_chi_high as u8,
            can_pon: cans.can_pon as u8,
            can_daiminkan: cans.can_daiminkan as u8,
            can_kakan: cans.can_kakan as u8,
            can_ankan: cans.can_ankan as u8,
            can_riichi: cans.can_riichi as u8,
            can_tsumo_agari: cans.can_tsumo_agari as u8,
            can_ron_agari: cans.can_ron_agari as u8,
            can_ryukyoku: cans.can_ryukyoku as u8,
            target_actor: cans.target_actor,
            num_kan_candidates,
            last_kawa_tile,
            is_riichi_declared: state.self_riichi_declared() as u8,
        };
        unsafe {
            *out_cans = out;
        }
        0
    })) {
        Ok(v) => v,
        Err(_) => -1,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_get_kan_tiles(
    handle: *const MortalStateHandle,
    out_tiles: *mut u8,
    cap: usize,
) -> i32 {
    if handle.is_null() {
        return -1;
    }
    if cap > 0 && out_tiles.is_null() {
        return -1;
    }
    match catch_unwind(AssertUnwindSafe(|| {
        let state = unsafe { &(*handle).inner };
        let ankan = state.ankan_candidates();
        let kakan = state.kakan_candidates();
        let total = ankan.len() + kakan.len();
        let to_write = total.min(cap).min(i32::MAX as usize);
        if to_write > 0 {
            let dst = unsafe { slice::from_raw_parts_mut(out_tiles, to_write) };
            for (i, tile) in ankan.iter().chain(kakan.iter()).take(to_write).enumerate() {
                dst[i] = tile.as_u8();
            }
        }
        to_write as i32
    })) {
        Ok(v) => v,
        Err(_) => -1,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_encode_v4(
    handle: *const MortalStateHandle,
    at_kan_select: u8,
    out_obs: *mut f32,
    obs_len: usize,
    out_mask: *mut u8,
    mask_len: usize,
    err_buf: *mut c_char,
    err_cap: usize,
) -> i32 {
    if handle.is_null() {
        write_cstr("null handle", err_buf, err_cap);
        return -1;
    }
    if out_obs.is_null() {
        write_cstr("null out_obs", err_buf, err_cap);
        return -1;
    }
    if out_mask.is_null() {
        write_cstr("null out_mask", err_buf, err_cap);
        return -1;
    }
    if obs_len < OBS_V4_LEN {
        write_cstr("obs_len too small (need >= 34408)", err_buf, err_cap);
        return -1;
    }
    if mask_len < MASK_LEN {
        write_cstr("mask_len too small (need >= 46)", err_buf, err_cap);
        return -1;
    }

    let result = catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        let state = unsafe { &(*handle).inner };
        let (obs, mask) = state.encode_obs(4, at_kan_select != 0);
        if obs.dim() != OBS_V4_SHAPE {
            return Err(format!("unexpected obs shape: {:?}", obs.dim()));
        }
        if mask.len() != MASK_LEN {
            return Err(format!("unexpected mask len: {}", mask.len()));
        }
        let obs_std = obs.as_standard_layout();
        let obs_src = obs_std
            .as_slice()
            .ok_or_else(|| "obs array not contiguous".to_owned())?;
        let obs_dst = unsafe { slice::from_raw_parts_mut(out_obs, OBS_V4_LEN) };
        obs_dst.copy_from_slice(obs_src);

        let mask_dst = unsafe { slice::from_raw_parts_mut(out_mask, MASK_LEN) };
        for (dst, &src) in mask_dst.iter_mut().zip(mask.iter()) {
            *dst = src as u8;
        }
        Ok(())
    }));

    match result {
        Ok(Ok(())) => 0,
        Ok(Err(msg)) => {
            write_cstr(&msg, err_buf, err_cap);
            -1
        }
        Err(payload) => {
            write_cstr(&panic_payload_to_string(payload), err_buf, err_cap);
            -1
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mortal_state_brief_info(
    handle: *const MortalStateHandle,
    out_buf: *mut c_char,
    out_cap: usize,
) -> i32 {
    if handle.is_null() || out_buf.is_null() || out_cap == 0 {
        return -1;
    }
    match catch_unwind(AssertUnwindSafe(|| {
        let state = unsafe { &(*handle).inner };
        let info = state.brief_info();
        let written = write_cstr(&info, out_buf, out_cap);
        written.min(i32::MAX as usize) as i32
    })) {
        Ok(v) => v,
        Err(_) => -1,
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct MortalSpRequest {
    pub tehai: [u8; 34],
    pub akas_in_hand: [u8; 3],
    pub tiles_seen: [u8; 34],
    pub akas_seen: [u8; 3],
    pub chis: [u8; 4],
    pub num_chis: u8,
    pub pons: [u8; 4],
    pub num_pons: u8,
    pub minkans: [u8; 4],
    pub num_minkans: u8,
    pub ankans: [u8; 4],
    pub num_ankans: u8,
    pub dora_indicators: [u8; 5],
    pub num_dora_indicators: u8,
    pub bakaze: u8,
    pub jikaze: u8,
    pub is_menzen: u8,
    pub can_riichi: u8,
    pub is_furiten: u8,
    pub kuitan_enabled: u8,
    pub min_han: u8,
    pub num_doras_in_fuuro: u8,
    pub can_discard: u8,
    pub tsumos_left: u8,
    pub objective: u8,
    pub ittsu_suit: i8,
    pub double_riichi_ok: u8,
    pub haitei_ok: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct MortalSpCandidate {
    pub tile: u8,
    pub shanten_after: i8,
    pub shanten_down: u8,
    pub recommend_riichi: u8,
    pub goal_prob: f32,
    pub goal_prob_riichi_now: f32,
    pub goal_prob_dama_hold: f32,
    pub win_prob: f32,
    pub tenpai_prob: f32,
    pub exp_points: f32,
    pub num_required_tiles: u8,
    pub ittsu_suit_used: i8,
    pub _pad: [u8; 2],
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct MortalSpResult {
    pub count: u32,
    pub cur_shanten: i8,
    pub usable: u8,
    pub best_ittsu_suit: i8,
    pub _pad: u8,
    pub candidates: [MortalSpCandidate; 14],
}

const _: () = assert!(std::mem::size_of::<MortalSpRequest>() == 114);
const _: () = assert!(std::mem::size_of::<MortalSpCandidate>() == 32);
const _: () = assert!(std::mem::size_of::<MortalSpResult>() == 456);

#[unsafe(no_mangle)]
pub extern "C" fn mortal_sp_evaluate(
    req: *const MortalSpRequest,
    out_res: *mut MortalSpResult,
    err_buf: *mut c_char,
    err_cap: usize,
) -> i32 {
    if req.is_null() {
        write_cstr("null req", err_buf, err_cap);
        return -1;
    }
    if out_res.is_null() {
        write_cstr("null out_res", err_buf, err_cap);
        return -1;
    }

    let result = catch_unwind(AssertUnwindSafe(|| -> Result<MortalSpResult, String> {
        let r = unsafe { &*req };

        let objective = GoalObjective::from_u8(r.objective)
            .ok_or_else(|| format!("invalid objective: {}", r.objective))?;

        if !(27..=30).contains(&r.bakaze) {
            return Err(format!("invalid bakaze: {}", r.bakaze));
        }
        if !(27..=30).contains(&r.jikaze) {
            return Err(format!("invalid jikaze: {}", r.jikaze));
        }

        let num_chis = (r.num_chis as usize).min(4);
        let num_pons = (r.num_pons as usize).min(4);
        let num_minkans = (r.num_minkans as usize).min(4);
        let num_ankans = (r.num_ankans as usize).min(4);
        let meld_count = num_chis + num_pons + num_minkans + num_ankans;
        if meld_count > 4 {
            return Err(format!("too many melds: {meld_count}"));
        }
        let tehai_len_div3 = (4 - meld_count) as u8;

        for &t in &r.chis[..num_chis] {
            if t >= 27 || t % 9 > 6 {
                return Err(format!("invalid chi tile: {t}"));
            }
        }
        for &t in &r.pons[..num_pons] {
            if t >= 34 {
                return Err(format!("invalid pon tile: {t}"));
            }
        }
        for &t in &r.minkans[..num_minkans] {
            if t >= 34 {
                return Err(format!("invalid minkan tile: {t}"));
            }
        }
        for &t in &r.ankans[..num_ankans] {
            if t >= 34 {
                return Err(format!("invalid ankan tile: {t}"));
            }
        }

        let num_dora_inds = (r.num_dora_indicators as usize).min(5);
        let mut dora_indicators = Vec::with_capacity(num_dora_inds);
        for &t in &r.dora_indicators[..num_dora_inds] {
            if t >= 34 {
                return Err(format!("invalid dora indicator tile: {t}"));
            }
            dora_indicators.push(Tile::try_from(t).map_err(|e| format!("invalid dora tile: {e}"))?);
        }

        let mut tehai = r.tehai;
        let mut tiles_seen = r.tiles_seen;
        let mut total_tehai = 0usize;
        for i in 0..34 {
            if tehai[i] > 4 {
                tehai[i] = 4;
            }
            total_tehai += tehai[i] as usize;
            tiles_seen[i] = tiles_seen[i].max(tehai[i]).min(4);
        }

        let can_discard = r.can_discard != 0;
        let expected_tehai = tehai_len_div3 as usize * 3 + if can_discard { 2 } else { 1 };
        if total_tehai != expected_tehai {
            return Err(format!(
                "tehai count mismatch: got {total_tehai}, expected {expected_tehai} (melds={meld_count}, can_discard={can_discard})"
            ));
        }

        const FIVE_IDXS: [usize; 3] = [4, 13, 22];
        let mut akas_in_hand = [false; 3];
        let mut akas_seen = [false; 3];
        for s in 0..3 {
            akas_in_hand[s] = r.akas_in_hand[s] != 0 && tehai[FIVE_IDXS[s]] > 0;
            akas_seen[s] =
                r.akas_seen[s] != 0 || akas_in_hand[s] || tiles_seen[FIVE_IDXS[s]] >= 4;
        }

        let is_menzen = r.is_menzen != 0 && num_chis == 0 && num_pons == 0 && num_minkans == 0;
        let can_riichi = is_menzen && r.can_riichi != 0;
        let tsumos_left = r.tsumos_left.clamp(1, 17);
        let min_han = r.min_han.clamp(1, 2);

        let init_state = InitState {
            tehai,
            akas_in_hand,
            tiles_seen,
            akas_seen,
        };
        let input = GoalCalcInput {
            tehai_len_div3,
            chis: &r.chis[..num_chis],
            pons: &r.pons[..num_pons],
            minkans: &r.minkans[..num_minkans],
            ankans: &r.ankans[..num_ankans],
            dora_indicators: &dora_indicators,
            bakaze: r.bakaze,
            jikaze: r.jikaze,
            is_menzen,
            can_riichi,
            is_furiten: r.is_furiten != 0,
            kuitan_enabled: r.kuitan_enabled != 0,
            min_han,
            num_doras_in_fuuro: r.num_doras_in_fuuro,
            objective,
            ittsu_suit: r.ittsu_suit,
            double_riichi_ok: r.double_riichi_ok != 0,
            haitei_ok: r.haitei_ok != 0,
        };

        let out = calc_goal(&input, init_state, can_discard, tsumos_left);
        let mut candidates = [MortalSpCandidate::default(); 14];
        let count = out.candidates.len().min(14);
        for (dst, src) in candidates.iter_mut().zip(out.candidates.iter().take(count)) {
            *dst = MortalSpCandidate {
                tile: src.tile.as_u8(),
                shanten_after: src.shanten_after,
                shanten_down: src.shanten_down as u8,
                recommend_riichi: src.recommend_riichi as u8,
                goal_prob: src.goal_prob,
                goal_prob_riichi_now: src.goal_prob_riichi_now,
                goal_prob_dama_hold: src.goal_prob_dama_hold,
                win_prob: src.win_prob,
                tenpai_prob: src.tenpai_prob,
                exp_points: src.exp_points,
                num_required_tiles: src.num_required_tiles,
                ittsu_suit_used: src.ittsu_suit_used,
                _pad: [0; 2],
            };
        }

        Ok(MortalSpResult {
            count: count as u32,
            cur_shanten: out.cur_shanten,
            usable: out.usable as u8,
            best_ittsu_suit: out.best_ittsu_suit,
            _pad: 0,
            candidates,
        })
    }));

    match result {
        Ok(Ok(res)) => {
            unsafe {
                *out_res = res;
            }
            0
        }
        Ok(Err(msg)) => {
            write_cstr(&msg, err_buf, err_cap);
            -1
        }
        Err(payload) => {
            write_cstr(&panic_payload_to_string(payload), err_buf, err_cap);
            -1
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn test_start_kyoku_tsumo_encode_v4() {
        let handle = mortal_state_create(0);
        assert!(!handle.is_null());

        let mut err_buf = [0 as c_char; 256];

        let start_kyoku = CString::new(
            r#"{"type":"start_kyoku","bakaze":"E","dora_marker":"5p","kyoku":1,"honba":0,"kyotaku":0,"oya":0,"scores":[25000,25000,25000,25000],"tehais":[["1m","2m","3m","4p","5pr","6p","7s","8s","9s","E","S","W","N"],["?","?","?","?","?","?","?","?","?","?","?","?","?"],["?","?","?","?","?","?","?","?","?","?","?","?","?"],["?","?","?","?","?","?","?","?","?","?","?","?","?"]]}"#,
        )
        .unwrap();
        let rc = mortal_state_update(handle, start_kyoku.as_ptr(), err_buf.as_mut_ptr(), err_buf.len());
        assert_eq!(rc, 0, "start_kyoku update failed");

        let tsumo = CString::new(r#"{"type":"tsumo","actor":0,"pai":"P"}"#).unwrap();
        let rc = mortal_state_update(handle, tsumo.as_ptr(), err_buf.as_mut_ptr(), err_buf.len());
        assert_eq!(rc, 0, "tsumo update failed");

        assert_eq!(mortal_state_can_act(handle), 1);

        let mut cans = MortalCans::default();
        assert_eq!(mortal_state_get_cans(handle, &mut cans), 0);
        assert_eq!(cans.can_discard, 1);

        let mut obs = vec![0.0f32; OBS_V4_LEN];
        let mut mask = vec![0u8; MASK_LEN];
        let rc = mortal_state_encode_v4(
            handle,
            0,
            obs.as_mut_ptr(),
            obs.len(),
            mask.as_mut_ptr(),
            mask.len(),
            err_buf.as_mut_ptr(),
            err_buf.len(),
        );
        assert_eq!(rc, 0, "encode_v4 failed");
        assert_eq!(obs.len(), 1012 * 34);
        assert!(obs.iter().all(|v| v.is_finite()));
        assert!(obs.iter().any(|&v| v != 0.0));
        assert_eq!(mask.len(), 46);
        assert!(mask[..37].iter().any(|&b| b != 0));

        mortal_state_destroy(handle);
    }

    #[test]
    fn test_mortal_sp_abi_sizes() {
        assert_eq!(std::mem::size_of::<MortalSpRequest>(), 114);
        assert_eq!(std::mem::size_of::<MortalSpCandidate>(), 32);
        assert_eq!(std::mem::size_of::<MortalSpResult>(), 456);
    }
}
