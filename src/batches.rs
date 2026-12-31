//! Build a fixed schedule of 256-lane workgroups with no cross-layer commands.
//! An object with several children sorts as a single unit. Preserve file order on ties.
use std::slice;

const LANES: u32 = 256;
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Key {
    layer: u32,
    z: i32,
    order: i32,
    first: u32,
    count: u32,
}
#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq)]
pub struct Span {
    start: u32,
    count: u32,
}

fn layout(keys: &mut [Key], ids: &mut [u32], ranges: &mut [Span]) -> Option<usize> {
    if keys.is_empty() || ids.len() > u32::MAX as usize { return None; }
    if keys.iter().any(|k| k.layer as usize >= ranges.len() ||
        k.count == 0 || k.first.checked_add(k.count).is_none()) { return None; }
    keys.sort_by_key(|k| (k.layer, k.z, k.order));
    ranges.fill(Span::default());
    let mut n = 0usize;
    for k in keys {
        let batch = &mut ranges[k.layer as usize];
        if batch.count == 0 {
            let end=n.next_multiple_of(LANES as usize);
            ids.get_mut(n..end)?.fill(u32::MAX);
            n=end;
            batch.start = n as u32 / LANES;
        }
        let end = n.checked_add(k.count as usize)?;
        let row = ids.get_mut(n..end)?;
        for (out, value) in row.iter_mut().zip(k.first..k.first + k.count) {
            *out = value;
        }
        n = end;
        batch.count = (n as u32).div_ceil(LANES) - batch.start;
    }
    let end=n.next_multiple_of(LANES as usize);
    ids.get_mut(n..end)?.fill(u32::MAX);
    Some(end)
}

/// # Safety
/// All three buffers are non-overlapping writable slices for the given lengths.
/// Only called during scene construction on the GL thread.
#[no_mangle]
pub unsafe extern "C" fn rm_layout(keys: *mut Key, n: usize, ids: *mut u32, size: usize,
                                  spans: *mut Span, layers: usize) -> usize {
    if keys.is_null() || ids.is_null() || spans.is_null() ||
       n > 4_000_000 || size > 12_000_000 || layers > 65536 { return 0; }
    layout(slice::from_raw_parts_mut(keys,n), slice::from_raw_parts_mut(ids,size),
           slice::from_raw_parts_mut(spans,layers)).unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn key(layer:u32, z:i32, order:i32, first:u32, count:u32) -> Key {
        Key { layer,z,order,first,count }
    }
    #[test]
    fn leaves_layers_separate_and_orders_children() {
        let mut keys=[key(2,0,2,6,256), key(0,0,4,2,2),key(0,-1,5,0,2),key(0,0,3,4,2)];
        let mut ids=[0;512];let mut spans=[Span::default();3];
        assert_eq!(layout(&mut keys,&mut ids,&mut spans),Some(512));
        assert_eq!(&ids[..6], &[0,1,4,5,2,3]);
        assert!(ids[6..256].iter().all(|&x| x==u32::MAX));
        assert_eq!(spans,[Span{start:0,count:1}, Span::default(),Span{start:1,count:1}]);
        assert_eq!(ids[511],261);
    }
    #[test]
    fn equal_keys_and_crossing_boundary() {
        let mut keys=[key(0,1,0,5,255),key(0,1,0,1,4)];
        let mut ids=[0;512];let mut spans=[Span::default()];
        assert_eq!(layout(&mut keys,&mut ids,&mut spans),Some(512));
        assert_eq!(&ids[254..259], &[259,1,2,3,4]);
        assert_eq!(spans[0].count,2);
    }
    #[test]
    fn rejects_invalid_inputs() {
        for k in [key(1,0,0,0,1),key(0,0,0,u32::MAX,1), key(0,0,0,0,257), key(0,0,0,0,0)] {
            assert!(layout(&mut [k], &mut [0;256], &mut [Span::default()]).is_none());
        }
    }
}
