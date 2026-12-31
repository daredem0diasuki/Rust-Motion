//! Fast path for GD 2.2091 x64 optimized decoration batches. The companion
//! SDK static_asserts are part of the ABI, not optional compatibility hints.
use cadence_core::{objects::{self, ObjectType}, world::SECTION_X_FACTOR};
use std::{ffi::c_void, ptr, slice};

const OUTER: usize = 0x278;
const MIDDLE: usize = 0x27c;
const X_LOCKED: usize = 0x2c8;
const POS_DIRTY: usize = 0x351;
const X: usize = 0x3b8;
const Y: usize = 0x3c0;
const KIND: usize = 0x3a0;
const ID: usize = 0x40c;
const OPTIMIZED: usize = 0x512;
const MAX_ID: usize = 8192;

struct Core {
    decoration: [bool; MAX_ID],
}

impl Core {
    fn new() -> Self {
        let mut decoration = [false; MAX_ID];
        for (i, allowed) in decoration.iter_mut().enumerate() {
            *allowed = objects::info(i as i32).is_some_and(|o| o.kind == ObjectType::DECORATION);
        }
        Self { decoration }
    }
}

#[no_mangle]
pub extern "C" fn motion_core() -> *const c_void {
    static CORE: std::sync::OnceLock<Core> = std::sync::OnceLock::new();
    (CORE.get_or_init(Core::new) as *const Core).cast()
}

#[inline(always)]
fn same_section(x: f64, factor: f64, old: i32) -> bool {
    // Use the game's doubles, including at the edge of the f32 Cadence grid.
    // All outliers and clamp ranges are delegated to GD.
    x >= 0.0 && x < 100_000.0 && (x * factor) as i32 == old
}

#[inline(always)]
unsafe fn read<T: Copy>(obj: *mut u8, offset: usize) -> T {
    ptr::read_unaligned(obj.add(offset).cast())
}

type Update = unsafe extern "C" fn(*mut c_void, *mut u8);

/// Build a per-attempt classification. The bridge invalidates this on reset or
/// any change to the ordered list of objects. No game state is modified here.
/// # Safety
/// The caller supplies n live pointers and n writable mask bytes.
#[no_mangle]
pub unsafe extern "C" fn motion_plan(
    core: *const c_void, objects: *const *mut u8, n: usize, mask: *mut u8
) -> bool {
    if core.is_null() || objects.is_null() || mask.is_null() || !(1..=1_000_000).contains(&n) {
        return false;
    }
    let table = &(*core.cast::<Core>()).decoration;
    let batch = slice::from_raw_parts(objects, n);
    let mut known = 0;
    for (i, &o) in batch.iter().enumerate() {
        // Cold plans inspect three dispersed cache lines per object. Only
        // issue non-faulting hints for members inside the same validated list.
        #[cfg(target_arch = "x86_64")]
        if let Some(&next) = batch.get(i + 16) {
            if !next.is_null() {
                use std::arch::x86_64::{_mm_prefetch, _MM_HINT_T0};
                for off in [OPTIMIZED, KIND, ID] {
                    _mm_prefetch(next.wrapping_add(off).cast(), _MM_HINT_T0);
                }
            }
        }
        if o.is_null() || read::<u8>(o, OPTIMIZED) == 0 || read::<i32>(o, KIND) != 7
        { return false; }
        let safe = table.get(read::<i32>(o, ID) as usize).copied().unwrap_or(false);
        mask.add(i).write(safe as u8);
        known += safe as usize;
    }
    // A few IDs are classified differently after GD loads the level.
    // Never elide section handling for those, even in a valid GD decoration batch.
    known * 100 >= n * 99
}

/// # Safety
/// Only the paired bridge may call this after a successful motion_plan for
/// the same live, ordered batch. The section callback cannot alter membership.
#[no_mangle]
pub unsafe extern "C" fn motion_apply(
    layer: *mut c_void, objects: *const *mut u8, n: usize, mask: *const u8,
    dx: f64, dy: f64, fx: f32, fy: f32, moved: *mut i32, update: Update
) -> usize {
    if layer.is_null() || objects.is_null() || moved.is_null() || mask.is_null()
        || !(1..=1_000_000).contains(&n) || fx != SECTION_X_FACTOR
        || !(fy >= 0.0 && fy <= 1.0) || !dx.is_finite() || !dy.is_finite()
    { return 0; }
    *moved = (*moved).wrapping_add(n as i32);
    1 + advance::<12>(objects, n, mask, dx, dy, fx, fy, |_, o| update(layer, o))
}

/// # Safety
/// The bridge validates membership first and calls this once per whole batch
/// on the main thread before publishing disjoint spans.
#[no_mangle]
pub unsafe extern "C" fn motion_begin(
    n: usize, dx: f64, dy: f64, fx: f32, fy: f32, moved: *mut i32
) -> bool {
    if moved.is_null() || !(1..=1_000_000).contains(&n) || fx != SECTION_X_FACTOR
        || !(fy >= 0.0 && fy <= 1.0) || !dx.is_finite() || !dy.is_finite()
    { return false; }
    *moved = (*moved).wrapping_add(n as i32);
    true
}

/// # Safety
/// Only after motion_plan and motion_begin. Live, unique objects with exclusive
/// access, n mask bytes and n slots in a separate output slice. No GD callbacks.
#[no_mangle]
pub unsafe extern "C" fn motion_span(
    objects: *const *mut u8, n: usize, mask: *const u8,
    dx: f64, dy: f64, fx: f32, fy: f32, pending: *mut *mut u8
) -> usize {
    motion_span_tuned(objects, n, mask, dx, dy, fx, fy, pending, 12)
}

/// # Safety
/// Same disjoint, live-span requirements as motion_span. Lookahead only
/// changes bounded prefetch hints, never the order of coordinate writes.
#[no_mangle]
pub unsafe extern "C" fn motion_span_tuned(
    objects: *const *mut u8, n: usize, mask: *const u8,
    dx: f64, dy: f64, fx: f32, fy: f32, pending: *mut *mut u8, distance: usize
) -> usize {
    let emit = |i, o| pending.add(i).write(o);
    match distance {
        6 => advance::<6>(objects,n,mask,dx,dy,fx,fy,emit),
        24 => advance::<24>(objects,n,mask,dx,dy,fx,fy,emit),
        _ => advance::<12>(objects,n,mask,dx,dy,fx,fy,emit),
    }
}

#[inline(always)]
unsafe fn advance<const AHEAD: usize>(
    objects: *const *mut u8, n: usize, mask: *const u8,
    dx: f64, dy: f64, fx: f32, fy: f32, emit: impl FnMut(usize, *mut u8)
) -> usize {
    if fy == 0.0 {
        advance_inner::<AHEAD, true>(objects,n,mask,dx,dy,fx,fy,emit)
    } else {
        advance_inner::<AHEAD, false>(objects,n,mask,dx,dy,fx,fy,emit)
    }
}

// GD's one-row grids still update world Y and dirty flags. For finite Y the
// clamped, scaled section index is zero, even for objects well below the floor.
#[inline(always)]
unsafe fn advance_inner<const AHEAD: usize, const FLAT: bool>(
    objects: *const *mut u8, n: usize, mask: *const u8,
    dx: f64, dy: f64, fx: f32, fy: f32, mut emit: impl FnMut(usize, *mut u8)
) -> usize {
    let batch = slice::from_raw_parts(objects, n);
    let mut crossings = 0;
    for (i, &o) in batch.iter().enumerate() {
        // The pointer table is contiguous but the GameObjects are scattered.
        #[cfg(target_arch = "x86_64")]
        if let Some(&next) = batch.get(i + AHEAD) {
            use std::arch::x86_64::{_mm_prefetch, _MM_HINT_T0};
            for off in [X, POS_DIRTY, OUTER, X_LOCKED] {
                _mm_prefetch(next.add(off).cast(), _MM_HINT_T0);
            }
        }
        let mut x = read::<f64>(o, X);
        let mut y = read::<f64>(o, Y);
        if dx != 0.0 && read::<u8>(o, X_LOCKED) == 0 {
            x += dx;
            ptr::write_unaligned(o.add(X).cast(), x);
        }
        if dy != 0.0 {
            y += dy;
            ptr::write_unaligned(o.add(Y).cast(), y);
        }
        ptr::write_unaligned(o.add(POS_DIRTY).cast::<u16>(), 0x0101);
        let col = read::<i32>(o, OUTER);
        let row=read::<i32>(o, MIDDLE);
        let row_ok = if FLAT { row==0 && y.is_finite() }
                     else { same_section(y,fy.into(),row) };
        if mask.add(i).read() == 0 || (col >= 0 && !(same_section(x, fx.into(), col) && row_ok)) {
            emit(crossings, o);
            crossings += 1;
        }
    }
    crossings
}

#[cfg(test)]
unsafe fn motion_batch(core: *const c_void, layer: *mut c_void, objects: *const *mut u8,
    n: usize, dx: f64, dy: f64, fx: f32, fy: f32, moved: *mut i32, update: Update) -> usize {
    let mut flags = vec![0; n];
    if !motion_plan(core, objects, n, flags.as_mut_ptr()) { return 0; }
    motion_apply(layer, objects, n, flags.as_ptr(), dx, dy, fx, fy, moved, update)
}

#[cfg(test)]
mod tests {
    use super::*;
    unsafe extern "C" fn mark(ctx: *mut c_void, _: *mut u8) { *ctx.cast::<i32>() += 1; }
    #[test]
    fn cadence_boundaries() {
        for x in [0.0f32, 99.99999, 100.0, 100.00001, 200.0, 5000.0, 23475.0] {
            assert!(same_section(x as f64, SECTION_X_FACTOR.into(), cadence_core::world::section_of(x)));
        }
        assert!(!same_section(100.000003, SECTION_X_FACTOR.into(), 0));
        assert!(!same_section(f64::NAN, 0.01, 0));
    }
    #[test]
    fn no_writes_when_unsupported() {
        let mut buf = [0u8; 0x520];
        let mut count = 0i32;
        let mut moved = 1;
        buf[OPTIMIZED] = 1;
        buf[KIND] = 7;
        for (id, dx, factor) in [
            (1i32, 1., SECTION_X_FACTOR), // Solid, despite forged type.
            (8, 1., SECTION_X_FACTOR),
            (-1, 1., SECTION_X_FACTOR),
            (507, f64::NAN, SECTION_X_FACTOR),
            (507, 1., 0.02),
        ] {
            buf[ID..ID+4].copy_from_slice(&id.to_le_bytes());
            let before = buf;
            let o = buf.as_mut_ptr();
            let result = unsafe {
                motion_batch(motion_core(), (&mut count as *mut i32).cast(), &o, 1,
                             dx, 9., factor, SECTION_X_FACTOR, &mut moved, mark)
            };
            assert_eq!(result, 0);
            assert_eq!(before, buf);
            assert_eq!((count, moved), (0, 1));
        }
    }
    #[test]
    fn classification_threshold_and_native_section_fallback() {
        let mut buf = vec![[0u8; 0x520]; 100];
        for row in &mut buf {
            row[OPTIMIZED] = 1;
            row[KIND] = 7;
            row[ID..ID+4].copy_from_slice(&507i32.to_le_bytes());
        }
        let mut moved = 0;
        let mut count = 0i32;
        let run = |data: &mut [[u8; 0x520]], hits: &mut i32, moved: &mut i32| {
            let items: Vec<_> = data.iter_mut().map(|r| r.as_mut_ptr()).collect();
            unsafe { motion_batch(motion_core(), (hits as *mut i32).cast(), items.as_ptr(),
                items.len(), 1.0, 0.0, SECTION_X_FACTOR, 0.01, moved, mark) }
        };
        buf[7][ID..ID+4].copy_from_slice(&(-1i32).to_le_bytes());
        let pristine = buf.clone();
        // 98 of 99 is just below 99%. No partial position updates allowed.
        assert_eq!(run(&mut buf[..99], &mut count, &mut moved), 0);
        assert_eq!(buf, pristine);
        assert_eq!((count, moved), (0, 0));
        // Even a single non-decoration on the GD side must disqualify the batch.
        buf[7][KIND] = 0;
        assert_eq!(run(&mut buf, &mut count, &mut moved), 0);
        buf[7][KIND] = 7;
        assert_eq!(buf, pristine);
        // At exactly 99%, send the unknown ID to GD despite no grid crossing.
        assert_eq!(run(&mut buf, &mut count, &mut moved), 2);
        assert_eq!((count, moved), (1, 100));
        assert!(buf.iter().all(|row| row[X..X+8] == 1f64.to_le_bytes()));
    }
    #[test]
    fn atomic_fallback_and_crossing() {
        let mut buf = [[0u8; 0x520]; 2];
        for row in &mut buf {
            row[OPTIMIZED] = 1;
            row[KIND] = 7;
            row[ID..ID+4].copy_from_slice(&507i32.to_le_bytes());
        }
        let mut moved = 0;
        let mut count = 0i32;
        let mut run = |data: &mut [[u8;0x520];2], hits: &mut i32| {
            let items = data.each_mut().map(|r| r.as_mut_ptr());
            unsafe { motion_batch(motion_core(), (hits as *mut i32).cast(), items.as_ptr(),
                2, 101.0, 12.0, SECTION_X_FACTOR, 0.01, &mut moved, mark) }
        };
        buf[1][OPTIMIZED] = 0;
        let pristine = buf;
        assert_eq!(run(&mut buf, &mut count), 0);
        assert_eq!(pristine, buf);
        buf[1][OPTIMIZED] = 1;
        buf[1][X_LOCKED] = 1;
        assert_eq!(run(&mut buf, &mut count), 2);
        assert_eq!((moved, count), (2, 1));
        for (i, row) in buf.iter().enumerate() {
            assert_eq!(&row[X..X+8], &(if i==0 {101f64} else {0f64}).to_le_bytes());
            assert_eq!(&row[Y..Y+8], &12f64.to_le_bytes());
            assert_eq!(&row[POS_DIRTY..POS_DIRTY+2], &[1, 1]);
        }
    }
    #[test]
    fn one_row_grid_preserves_y_and_repairs_stale_cells() {
        let mut data=[[0u8;0x520];7];
        let inputs=[(-80.,0), (0.,0), (245.,0), (120000.,0), (-1.,2), (f64::NAN,0), (5.,0)];
        for (i,(y,old)) in inputs.into_iter().enumerate(){
            data[i][X..X+8].copy_from_slice(&(if i==6 {99.5f64} else {0.}).to_le_bytes());
            data[i][Y..Y+8].copy_from_slice(&(y as f64).to_le_bytes());
            data[i][MIDDLE..MIDDLE+4].copy_from_slice(&(old as i32).to_le_bytes());
        }
        let ptrs=data.each_mut().map(|r|r.as_mut_ptr());
        let mut moved=0;
        let mut flags=[1u8;7];flags[2]=0;
        let mut callbacks=[ptr::null_mut();7];
        let mut count=0i32;
        let mut serial=data;
        let serial_ptrs=serial.each_mut().map(|r|r.as_mut_ptr());
        let m=unsafe{
            assert!(motion_begin(7,2.,-50.,SECTION_X_FACTOR,0.,&mut moved));
            motion_span_tuned(ptrs.as_ptr(),7,flags.as_ptr(),2.,-50.,SECTION_X_FACTOR,0.,callbacks.as_mut_ptr(),12)
        };
        let mut other=0;
        let result=unsafe {motion_apply((&mut count as *mut i32).cast(),serial_ptrs.as_ptr(),7,flags.as_ptr(),
            2.,-50.,SECTION_X_FACTOR,0.,&mut other,mark)};
        assert_eq!((m,moved,other,result,count),(4,7,7,5,4));
        assert_eq!(&callbacks[..m],&[ptrs[2],ptrs[4],ptrs[5],ptrs[6]]);
        assert!(data==serial);
        for i in 0..data.len(){
            assert_eq!(&data[i][POS_DIRTY..POS_DIRTY+2],&[1,1]);
            assert_eq!(&data[i][Y..Y+8],&(inputs[i].0-50.).to_le_bytes());
        }
    }
    #[test]
    fn reject_split_before_any_mutation() {
        for (n, dx, dy, fx, fy) in [
            (0, 1., 0., SECTION_X_FACTOR, 0.01),
            (1_000_001, 1., 0., SECTION_X_FACTOR, 0.01),
            (5000, f64::INFINITY, 0., SECTION_X_FACTOR, 0.01),
            (5000, 0., f64::NAN, SECTION_X_FACTOR, 0.01),
            (5000, 0., 1., 0.02, 0.01),
            (5000, 0., 1., SECTION_X_FACTOR, -0.01),
            (5000, 0., 1., SECTION_X_FACTOR, f32::NAN),
        ] {
            let mut moved = 17;
            assert!(!unsafe { motion_begin(n, dx, dy, fx, fy, &mut moved) });
            assert_eq!(moved, 17);
        }
    }

    // Run in reverse chunk order to exercise the same output slices as helpers.
    // Compare every byte and each ordered callback, including unclassified IDs.
    #[test]
    fn out_of_order_spans_match_immediate_callbacks() {
        const N: usize = 4099;
        const CHUNK: usize = 384;
        unsafe extern "C" fn record(ctx: *mut c_void, obj: *mut u8) {
            (*ctx.cast::<Vec<*mut u8>>()).push(obj);
        }
        let mut data = vec![[0u8; 0x520]; N];
        for (i, row) in data.iter_mut().enumerate() {
            row[KIND] = 7;
            row[OPTIMIZED] = 1;
            row[X_LOCKED] = (i%7 == 0) as u8;
            let id = if i%200==0 { -1i32 } else { 507 };
            row[ID..ID+4].copy_from_slice(&id.to_le_bytes());
            let x = [-8., 0., 99.99999, 100., 100.00001, 310., 99999.9][i%7] as f64;
            row[X..X+8].copy_from_slice(&x.to_le_bytes());
            row[Y..Y+8].copy_from_slice(&(i as f64%103.).to_le_bytes());
            if i%13==0 { row[OUTER..OUTER+4].copy_from_slice(&(-1i32).to_le_bytes()); }
        }
        for (dx,dy) in [(0.,0.), (8.,0.), (0.,-12.), (-3.5,5.75)] {
            let mut serial = data.clone();
            let mut split = data.clone();
            let refs: Vec<_> = serial.iter_mut().map(|r|r.as_mut_ptr()).collect();
            let ptrs: Vec<_> = split.iter_mut().map(|r|r.as_mut_ptr()).collect();
            let mut mask = vec![0u8;N];
            let mut requested: Vec<*mut u8> = Vec::new();
            let mut pending = vec![ptr::null_mut::<u8>();N];
            let mut counts = vec![0;N.div_ceil(CHUNK)];
            let mut moved = i32::MAX-1;
            let mut other = moved;
            unsafe {
                assert!(motion_plan(motion_core(),ptrs.as_ptr(),N,mask.as_mut_ptr()));
                let count = motion_apply((&mut requested as *mut Vec<*mut u8>).cast(),
                    refs.as_ptr(),N,mask.as_ptr(),dx,dy,SECTION_X_FACTOR,0.01,&mut moved,record);
                assert!(motion_begin(N,dx,dy,SECTION_X_FACTOR,0.01,&mut other));
                for i in (0..counts.len()).rev() {
                    let start = i*CHUNK;
                    counts[i] = motion_span_tuned(ptrs.as_ptr().add(start),CHUNK.min(N-start),
                        mask.as_ptr().add(start),dx,dy,SECTION_X_FACTOR,0.01,
                        pending.as_mut_ptr().add(start),[6,12,24][i%3]);
                }
                assert_eq!(moved, other);
                assert_eq!(count, 1+counts.iter().sum::<usize>());
            }
            let expected = requested.iter().map(|&p| p as usize-refs[0] as usize);
            let got = pending.chunks(CHUNK).zip(counts)
                .flat_map(|(p,n)|p[..n].iter()).map(|&p|p as usize-ptrs[0] as usize);
            assert!(expected.eq(got));
            assert!(serial == split);
        }
    }
}

mod lazy;

mod batches;
