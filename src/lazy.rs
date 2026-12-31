//! The packed copy is canonical for remote decorative members only.
//! All doubles advance in trigger order, including subpixel motion. The masks
//! say which members must be published immediately to the game's section grid.
use std::arch::asm;
#[repr(C, align(32))]
#[derive(Clone,Copy,Debug,PartialEq)]
pub struct Tile { x:[f64;32], y:[f64;32] }

#[inline]
fn advance_one(x:&mut f64, d:f64, f:f64)->bool {
    let before=*x;
    if d!=0.0 { *x+=d; }
    *x>=100_000.0 || (before.max(0.)*f) as i32 != (x.max(0.)*f) as i32
}

fn scalar(tile:&mut Tile, dx:f64, dy:f64, f:f64)->u32 {
    let mut mask=0;
    for i in 0..32 {
        let cross=advance_one(&mut tile.x[i],dx,f) | advance_one(&mut tile.y[i],dy,f);
        mask |= (cross as u32)<<i;
    }
    mask
}

// A lane that leaves the supported domain is retired by the caller.
// Skip +/-0.0 updates so a negative-zero world coordinate keeps its sign.
#[target_feature(enable="avx2")]
unsafe fn packed(tile:&mut Tile, delta:&[f64;4])->u32 {
    let out:u32;
    asm!(
        "vbroadcastsd ymm0, qword ptr [{d}]",
        "vbroadcastsd ymm1, qword ptr [{d}+8]",
        "vbroadcastsd ymm2, qword ptr [{d}+16]",
        "vbroadcastsd ymm3, qword ptr [{d}+24]",
        "vxorpd ymm4, ymm4, ymm4",
        "vcmpeqpd ymm5, ymm0, ymm4",
        "vcmpeqpd ymm6, ymm1, ymm4",
        "xor {mask:e}, {mask:e}",
        "mov {offset}, 224",
        "2:",
        "vmovapd ymm7, [{p}+{offset}]",
        "vmovapd ymm8, [{p}+{offset}+256]",
        "vaddpd ymm9, ymm7, ymm0",
        "vaddpd ymm10, ymm8, ymm1",
        "vblendvpd ymm9, ymm9, ymm7, ymm5",
        "vblendvpd ymm10, ymm10, ymm8, ymm6",
        "vmovapd [{p}+{offset}], ymm9",
        "vmovapd [{p}+{offset}+256], ymm10",
        "vmaxpd ymm7, ymm7, ymm4",
        "vmaxpd ymm8, ymm8, ymm4",
        "vmaxpd ymm9, ymm9, ymm4",
        "vmaxpd ymm10, ymm10, ymm4",
        "vmulpd ymm7, ymm7, ymm2",
        "vmulpd ymm8, ymm8, ymm2",
        "vmulpd ymm11, ymm9, ymm2",
        "vmulpd ymm12, ymm10, ymm2",
        "vcvttpd2dq xmm7, ymm7",
        "vcvttpd2dq xmm8, ymm8",
        "vcvttpd2dq xmm11, ymm11",
        "vcvttpd2dq xmm12, ymm12",
        "vpcmpeqd xmm7, xmm7, xmm11",
        "vpcmpeqd xmm8, xmm8, xmm12",
        "vpand xmm7, xmm7, xmm8",
        "vmovmskps {t:e}, xmm7",
        "vmaxpd ymm12, ymm9, ymm10",
        "vcmpltpd ymm12, ymm12, ymm3",
        "vmovmskpd {v:e}, ymm12",
        "and {t:e}, {v:e}",
        "xor {t:e}, 15",
        "shl {mask:e}, 4",
        "or {mask:e}, {t:e}",
        "sub {offset}, 32",
        "jns 2b",
        p=in(reg) tile, d=in(reg) delta.as_ptr(), mask=out(reg) out,
        t=out(reg) _, v=out(reg) _, offset=out(reg) _,
        out("ymm0") _, out("ymm1") _, out("ymm2") _, out("ymm3") _,
        out("ymm4") _, out("ymm5") _, out("ymm6") _, out("ymm7") _,
        out("ymm8") _, out("ymm9") _, out("ymm10") _, out("ymm11") _, out("ymm12") _,
        options(nostack)
    );
    out
}
#[target_feature(enable="avx2")]
unsafe fn avx(tiles:&mut [Tile], masks:&mut [u32], d:&[f64;4]) {
    for (t,m) in tiles.iter_mut().zip(masks.iter_mut()) { *m=packed(t,d); }
}

/// # Safety
/// Caller provides disjoint aligned arrays of n active blocks, a finite
/// displacement and factor, and finite inputs in the supported domain.
#[no_mangle]
pub unsafe extern "C" fn lazy_advance(p:*mut Tile, m:*mut u32,n:usize,dx:f64,dy:f64,f:f64) {
    let tiles=std::slice::from_raw_parts_mut(p,n);
    let masks=std::slice::from_raw_parts_mut(m,n);
    if is_x86_feature_detected!("avx2") {avx(tiles,masks,&[dx,dy,f,100_000.0]);}
    else {for (t,m) in tiles.iter_mut().zip(masks.iter_mut()) { *m=scalar(t,dx,dy,f); }}
}
#[cfg(test)]
mod test {
    use super::*;
    #[test]
    fn check_fast_masks_and_all_coordinate_bits() {
        let f=0.01f32 as f64;
        for k in 0..1024 {
            let mut t=Tile{x:[0.;32],y:[0.;32]};
            for i in 0..32 {
                t.x[i]=(((i*47+k*17)%1000) as f64)/f + (k%7) as f64*0.000002;
                t.y[i]=((i*997+k*7)%1200) as f64*0.1011;
            }
            t.y[0]=-0.0;
            t.x[8]=-249.875;
            t.x[31]=-1200.;
            let mut a=t;
            let dx=[0.,0.00001,-1.125,895.5,-600.0,0.00000001][k%6];
            let dy=[0.,-0.,-4.,67.0,110000.][k%5];
            let mut mask=0;
            unsafe { lazy_advance(&mut a,&mut mask,1,dx,dy,f); }
            assert_eq!(mask, scalar(&mut t,dx,dy,f));
            assert_eq!(t.x.map(f64::to_bits),a.x.map(f64::to_bits));
            assert_eq!(t.y.map(f64::to_bits),a.y.map(f64::to_bits));
        }
    }
}
