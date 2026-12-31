// SPDX-License-Identifier: Apache-2.0
//! Numbers with a fixed binary point: the little of the crate `fixed` that embassy-rp uses for its clock dividers (PIO,
//! PWM) and embassy-nrf for its temperature and microphone, under the same names, so that programs written for the whole crate compile here too.
//!
//! The whole crate, with what it brings, is a third of what the browser would load to compile a program in Rust. This
//! one has the unsigned numbers of 16, 32 and 64 bits and the signed ones of 8 and 32, made from and into numbers, compared, added, subtracted,
//! multiplied and divided. What does not fit is a panic, always.
#![no_std]

use core::cmp::Ordering;
use core::fmt;
use core::marker::PhantomData;
use core::ops::{Add, Div, Mul, Sub};

use traits::{FromFixed, ToFixed};
use types::extra::Unsigned;

pub mod types {
    pub mod extra {
        /// The number of bits after the point, as a type
        pub trait Unsigned: Copy + 'static {
            const U32: u32;
        }
        macro_rules! bits {
            ($($name:ident $n:literal)*) => {$(
                #[derive(Clone, Copy, Debug, PartialEq, Eq)]
                pub struct $name;
                impl Unsigned for $name {
                    const U32: u32 = $n;
                }
            )*};
        }
        bits!(U0 0 U1 1 U2 2 U3 3 U4 4 U5 5 U6 6 U7 7 U8 8 U9 9 U10 10 U11 11 U12 12 U13 13 U14 14 U15 15 U16 16 U24 24 U32 32);
    }
    pub type U12F4 = crate::FixedU16<extra::U4>;
    pub type U8F8 = crate::FixedU16<extra::U8>;
    pub type U24F8 = crate::FixedU32<extra::U8>;
    pub type U16F16 = crate::FixedU32<extra::U16>;
    pub type I7F1 = crate::FixedI8<extra::U1>;
    pub type I30F2 = crate::FixedI32<extra::U2>;
    pub type U56F8 = crate::FixedU64<extra::U8>;
}

pub mod traits {
    /// A number that can be made into one with a fixed point: `1.5.to_fixed()`
    pub trait ToFixed: Copy {
        /// The value times two to the power of `frac`; `None` if it does not fit
        #[doc(hidden)]
        fn scaled(self, frac: u32) -> Option<i128>;
        fn to_fixed<F: FromFixed>(self) -> F {
            self.checked_to_fixed().expect("overflow")
        }
        fn checked_to_fixed<F: FromFixed>(self) -> Option<F> {
            F::unscaled(self.scaled(F::FRAC)?, F::FRAC)
        }
    }
    /// A number that can be made from one with a fixed point: `x.to_num::<f32>()`
    pub trait FromFixed: Copy {
        /// The bits after the point this one has itself
        #[doc(hidden)]
        const FRAC: u32;
        #[doc(hidden)]
        fn unscaled(bits: i128, frac: u32) -> Option<Self>;
    }
}

macro_rules! ints {
    ($($t:ident)*) => {$(
        impl ToFixed for $t {
            #[inline]
            fn scaled(self, frac: u32) -> Option<i128> {
                Some((self as i128) << frac)
            }
        }
        impl FromFixed for $t {
            const FRAC: u32 = 0;
            #[inline]
            fn unscaled(bits: i128, frac: u32) -> Option<Self> {
                (bits >> frac).try_into().ok()
            }
        }
    )*};
}
ints!(u8 u16 u32 u64 usize i8 i16 i32 i64 isize);

macro_rules! floats {
    ($($t:ident)*) => {$(
        impl ToFixed for $t {
            /// To the nearest, the even one of two as near
            fn scaled(self, frac: u32) -> Option<i128> {
                let v = self as f64 * (1u64 << frac) as f64;
                if !(-1e19..1e20).contains(&v) {
                    return None;
                }
                let down = v as i128;
                let rest = v - down as f64;
                Some(match rest {
                    r if r > 0.5 || (r == 0.5 && down & 1 == 1) => down + 1,
                    r if r < -0.5 || (r == -0.5 && down & 1 == 1) => down - 1,
                    _ => down,
                })
            }
        }
        impl FromFixed for $t {
            const FRAC: u32 = 0;
            #[inline]
            fn unscaled(bits: i128, frac: u32) -> Option<Self> {
                Some(bits as $t / (1u64 << frac) as $t)
            }
        }
    )*};
}
floats!(f32 f64);

macro_rules! fixed {
    ($name:ident $bits:ident $wide:ident; $($from:ident)*) => {
        #[repr(transparent)]
        pub struct $name<Frac> {
            bits: $bits,
            frac: PhantomData<Frac>,
        }

        impl<Frac> $name<Frac> {
            #[inline]
            pub const fn from_bits(bits: $bits) -> Self {
                Self { bits, frac: PhantomData }
            }
            #[inline]
            pub const fn to_bits(self) -> $bits {
                self.bits
            }
        }

        impl<Frac: Unsigned> $name<Frac> {
            pub const ZERO: Self = Self::from_bits(0);
            pub const MIN: Self = Self::from_bits($bits::MIN);
            pub const MAX: Self = Self::from_bits($bits::MAX);
            pub const ONE: Self = Self::from_bits(1 << Frac::U32);

            #[inline]
            pub fn from_num<T: ToFixed>(v: T) -> Self {
                v.to_fixed()
            }
            #[inline]
            pub fn checked_from_num<T: ToFixed>(v: T) -> Option<Self> {
                v.checked_to_fixed()
            }
            #[inline]
            pub fn to_num<T: FromFixed>(self) -> T {
                self.to_fixed()
            }
            #[inline]
            pub const fn saturating_add(self, other: Self) -> Self {
                Self::from_bits(self.bits.saturating_add(other.bits))
            }
            /// The whole part
            #[inline]
            pub const fn int(self) -> Self {
                Self::from_bits(self.bits >> Frac::U32 << Frac::U32)
            }
            /// What is after the point
            #[inline]
            pub const fn frac(self) -> Self {
                Self::from_bits(self.bits - self.int().bits)
            }
        }

        impl<Frac> Clone for $name<Frac> {
            #[inline]
            fn clone(&self) -> Self {
                *self
            }
        }
        impl<Frac> Copy for $name<Frac> {}
        impl<Frac> Default for $name<Frac> {
            fn default() -> Self {
                Self::from_bits(0)
            }
        }

        impl<Frac: Unsigned> ToFixed for $name<Frac> {
            /// What goes beyond the last bit is cut off
            #[inline]
            fn scaled(self, frac: u32) -> Option<i128> {
                Some((self.bits as i128) << frac >> Frac::U32)
            }
            #[inline]
            fn checked_to_fixed<F: FromFixed>(self) -> Option<F> {
                F::unscaled(self.bits as i128, Frac::U32)
            }
        }
        impl<Frac: Unsigned> FromFixed for $name<Frac> {
            const FRAC: u32 = Frac::U32;
            #[inline]
            fn unscaled(bits: i128, frac: u32) -> Option<Self> {
                Some(Self::from_bits((bits << Frac::U32 >> frac).try_into().ok()?))
            }
        }

        impl<Frac> PartialEq for $name<Frac> {
            #[inline]
            fn eq(&self, other: &Self) -> bool {
                self.bits == other.bits
            }
        }
        impl<Frac> Eq for $name<Frac> {}
        impl<Frac> PartialOrd for $name<Frac> {
            #[inline]
            fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
                Some(self.cmp(other))
            }
        }
        impl<Frac> Ord for $name<Frac> {
            #[inline]
            fn cmp(&self, other: &Self) -> Ordering {
                self.bits.cmp(&other.bits)
            }
        }
        fixed!(@compare $name u8 u16 u32 u64 i32 i64);
        $(impl<Frac: Unsigned> From<$from> for $name<Frac> {
            #[inline]
            fn from(v: $from) -> Self {
                v.to_fixed()
            }
        })*

        impl<Frac: Unsigned> Add for $name<Frac> {
            type Output = Self;
            #[inline]
            fn add(self, other: Self) -> Self {
                Self::from_bits(self.bits.checked_add(other.bits).expect("overflow"))
            }
        }
        impl<Frac: Unsigned> Sub for $name<Frac> {
            type Output = Self;
            #[inline]
            fn sub(self, other: Self) -> Self {
                Self::from_bits(self.bits.checked_sub(other.bits).expect("overflow"))
            }
        }
        impl<Frac: Unsigned> Mul for $name<Frac> {
            type Output = Self;
            #[inline]
            fn mul(self, other: Self) -> Self {
                let v = self.bits as $wide * other.bits as $wide >> Frac::U32;
                Self::from_bits(v.try_into().expect("overflow"))
            }
        }
        impl<Frac: Unsigned> Div for $name<Frac> {
            type Output = Self;
            #[inline]
            fn div(self, other: Self) -> Self {
                let v = ((self.bits as $wide) << Frac::U32) / other.bits as $wide;
                Self::from_bits(v.try_into().expect("overflow"))
            }
        }

        impl<Frac: Unsigned> Mul<$bits> for $name<Frac> {
            type Output = Self;
            #[inline]
            fn mul(self, n: $bits) -> Self {
                Self::from_bits(self.bits.checked_mul(n).expect("overflow"))
            }
        }
        impl<Frac: Unsigned> Div<$bits> for $name<Frac> {
            type Output = Self;
            #[inline]
            fn div(self, n: $bits) -> Self {
                Self::from_bits(self.bits / n)
            }
        }

        impl<Frac: Unsigned> fmt::Display for $name<Frac> {
            fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                fmt::Display::fmt(&self.to_num::<f64>(), f)
            }
        }
        impl<Frac: Unsigned> fmt::Debug for $name<Frac> {
            fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                fmt::Display::fmt(self, f)
            }
        }
    };
    (@compare $name:ident $($t:ident)*) => {$(
        impl<Frac: Unsigned> PartialEq<$t> for $name<Frac> {
            #[inline]
            fn eq(&self, other: &$t) -> bool {
                self.bits as i128 == (*other as i128) << Frac::U32
            }
        }
        impl<Frac: Unsigned> PartialOrd<$t> for $name<Frac> {
            #[inline]
            fn partial_cmp(&self, other: &$t) -> Option<Ordering> {
                (self.bits as i128).partial_cmp(&((*other as i128) << Frac::U32))
            }
        }
    )*};
}
fixed!(FixedU16 u16 u32; u8);
fixed!(FixedU32 u32 u64; u8 u16);
fixed!(FixedU64 u64 u128; u8 u16 u32);
fixed!(FixedI8 i8 i16;);
fixed!(FixedI32 i32 i64; i8 i16);
