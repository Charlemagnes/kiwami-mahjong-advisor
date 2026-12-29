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

use crate::consts::{ACTION_SPACE, obs_shape};
use crate::mjai::Event;
use crate::state::PlayerState;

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
}
