//! CPU execution of validated Naga expressions. Each function has one reusable
//! register file: WGSL disallows recursion, and Naga orders callees first.
use alloc::{boxed::Box, string::String, vec, vec::Vec};
use core::ffi::{CStr, c_char};
use libm::*;
use naga::{
    Block, Expression as E, Function, Handle as H, Module, ScalarKind as K, Statement as S,
    TypeInner,
};

const PRELUDE: &str = "
struct Nsh {size: vec2f, time: f32, scale: f32, progress: f32, @size(12) overflow: f32}
@group(0) @binding(0) var<uniform> nsh: Nsh;
@group(0) @binding(2) var nsh_sampler: sampler;
@group(0) @binding(3) var nsh_content: texture_2d<f32>;
@group(0) @binding(4) var nsh_backdrop: texture_2d<f32>;
@group(0) @binding(5) var nsh_from: texture_2d<f32>;
@group(0) @binding(6) var nsh_to: texture_2d<f32>;
fn sample_content(p:vec2f)->vec4f {return textureSampleLevel(nsh_content,nsh_sampler,p,0.0);}
fn sample_backdrop(p:vec2f)->vec4f {return textureSampleLevel(nsh_backdrop,nsh_sampler,p,0.0);}
fn sample_from(p:vec2f)->vec4f {return textureSampleLevel(nsh_from,nsh_sampler,p,0.0);}
fn sample_to(p:vec2f)->vec4f {return textureSampleLevel(nsh_to,nsh_sampler,p,0.0);}
";

#[derive(Clone, Copy)]
struct V {
    d: [f32; 4],
    n: usize,
    k: K,
}
const ZERO: V = V {
    d: [0.; 4],
    n: 1,
    k: K::Float,
};
fn num(x: f32) -> V {
    V { d: [x; 4], ..ZERO }
}
fn uint(x: u32) -> V {
    V {
        k: K::Uint,
        ..num(f32::from_bits(x))
    }
}
fn sint(x: i32) -> V {
    V {
        k: K::Sint,
        ..uint(x as u32)
    }
}
fn flag(x: bool) -> f32 {
    if x { 1. } else { 0. }
}
impl V {
    fn lane(self, i: usize) -> f32 {
        self.d[if self.n == 1 { 0 } else { i }]
    }
    fn first(self) -> f32 {
        self.d[0]
    }
    fn index(self) -> usize {
        self.first().to_bits() as usize
    }
    fn number(self, i: usize) -> f32 {
        let x = self.lane(i);
        match self.k {
            K::Uint => x.to_bits() as f32,
            K::Sint => (x.to_bits() as i32) as f32,
            _ => x,
        }
    }
    fn lane_value(self, i: usize) -> Option<Self> {
        (i < self.n).then(|| V {
            k: self.k,
            ..num(self.d[i])
        })
    }
    fn map(self, mut f: impl FnMut(usize) -> f32) -> Self {
        let mut v = self;
        for i in 0..v.n {
            v.d[i] = f(i)
        }
        v
    }
    fn dot(self, b: V) -> f32 {
        (0..self.n).map(|i| self.d[i] * b.d[i]).sum()
    }
    fn binary(self, op: naga::BinaryOperator, b: V) -> Self {
        use naga::BinaryOperator::*;
        let mut v = V {
            n: self.n.max(b.n),
            ..self
        }
        .map(|i| {
            let (x, y) = (self.lane(i), b.lane(i));
            if matches!(self.k, K::Uint | K::Sint) {
                let (u, w) = (x.to_bits(), y.to_bits());
                let (a, c) = if self.k == K::Uint {
                    (u as i64, w as i64)
                } else {
                    (u as i32 as i64, w as i32 as i64)
                };
                return f32::from_bits(match op {
                    Add => u.wrapping_add(w),
                    Subtract => u.wrapping_sub(w),
                    Multiply => u.wrapping_mul(w),
                    Divide => a.checked_div(c).unwrap_or(a) as u32,
                    Modulo => a.checked_rem(c).unwrap_or(0) as u32,
                    ShiftLeft => u.wrapping_shl(w),
                    ShiftRight => (a >> (w & 31)) as u32,
                    And => u & w,
                    InclusiveOr => u | w,
                    ExclusiveOr => u ^ w,
                    Less => return flag(a < c),
                    LessEqual => return flag(a <= c),
                    Greater => return flag(a > c),
                    GreaterEqual => return flag(a >= c),
                    Equal => return flag(a == c),
                    NotEqual => return flag(a != c),
                    _ => 0,
                });
            }
            match op {
                Add => x + y,
                Subtract => x - y,
                Multiply => x * y,
                Divide => x / y,
                Modulo => fmodf(x, y),
                Equal => flag(x == y),
                NotEqual => flag(x != y),
                Less => flag(x < y),
                Greater => flag(x > y),
                LessEqual => flag(x <= y),
                GreaterEqual => flag(x >= y),
                And | LogicalAnd => flag(x != 0. && y != 0.),
                InclusiveOr | LogicalOr => flag(x != 0. || y != 0.),
                ExclusiveOr => flag(x != y),
                _ => 0.,
            }
        });
        if matches!(
            op,
            Equal | NotEqual | Less | Greater | LessEqual | GreaterEqual | LogicalAnd | LogicalOr
        ) {
            v.k = K::Bool
        }
        v
    }
    fn math(self, op: naga::MathFunction, b: V, c: V) -> Option<Self> {
        use naga::MathFunction::*;
        let len = || sqrtf(self.dot(self));
        match op {
            Dot => return Some(num(self.dot(b))),
            Length => return Some(num(len())),
            Normalize => {
                let l = len();
                return Some(self.map(|i| self.d[i] / l));
            }
            Distance => {
                let d = self.binary(naga::BinaryOperator::Subtract, b);
                return Some(num(sqrtf(d.dot(d))));
            }
            Cross => {
                return Some(self.map(|i| {
                    let j = (i + 1) % 3;
                    let k = (i + 2) % 3;
                    self.d[j] * b.d[k] - self.d[k] * b.d[j]
                }));
            }
            Reflect => return Some(self.map(|i| self.d[i] - 2. * self.dot(b) * b.d[i])),
            _ => {}
        }
        let mut out = self;
        for i in 0..self.n {
            let (x, y, z) = (self.number(i), b.number(i), c.number(i));
            let r = match op {
                Abs => x.abs(),
                Min => x.min(y),
                Max => x.max(y),
                Clamp => x.max(y).min(z),
                Saturate => x.clamp(0., 1.),
                Cos => cosf(x),
                Sin => sinf(x),
                Tan => tanf(x),
                Cosh => coshf(x),
                Sinh => sinhf(x),
                Tanh => tanhf(x),
                Acos => acosf(x),
                Asin => asinf(x),
                Atan => atanf(x),
                Atan2 => atan2f(x, y),
                Asinh => asinhf(x),
                Acosh => acoshf(x),
                Atanh => atanhf(x),
                Radians => x.to_radians(),
                Degrees => x.to_degrees(),
                Ceil => ceilf(x),
                Floor => floorf(x),
                Round => rintf(x),
                Fract => x - floorf(x),
                Trunc => truncf(x),
                Exp => expf(x),
                Exp2 => exp2f(x),
                Log => logf(x),
                Log2 => log2f(x),
                Pow => powf(x, y),
                Sign => flag(x > 0.) - flag(x < 0.),
                Fma => fmaf(x, y, z),
                Mix => x + (y - x) * z,
                Step => flag(y >= x),
                SmoothStep => {
                    let t = ((z - x) / (y - x)).clamp(0., 1.);
                    t * t * (3. - 2. * t)
                }
                Sqrt => sqrtf(x),
                InverseSqrt => 1. / sqrtf(x),
                _ => return None,
            };
            out.d[i] = match out.k {
                K::Sint => sint(r as i32).first(),
                K::Uint => uint(r as u32).first(),
                _ => r,
            };
        }
        Some(out)
    }
}
fn zero(m: &Module, ty: H<naga::Type>) -> Option<V> {
    Some(match m.types[ty].inner {
        TypeInner::Scalar(s) => V { k: s.kind, ..ZERO },
        TypeInner::Vector { size, scalar } => V {
            n: size as usize,
            k: scalar.kind,
            ..ZERO
        },
        _ => return None,
    })
}
fn construct(m: &Module, e: &E, r: &[V], constants: &[V]) -> Option<V> {
    use naga::Literal::*;
    Some(match *e {
        E::Literal(l) => match l {
            F32(x) => num(x),
            I32(x) => sint(x),
            U32(x) => uint(x),
            Bool(x) => V {
                k: K::Bool,
                ..num(flag(x))
            },
            _ => return None,
        },
        E::Constant(h) => *constants.get(m.constants[h].init.index())?,
        E::ZeroValue(t) => zero(m, t)?,
        E::Compose { ty, ref components } => {
            let mut v = zero(m, ty)?;
            let mut j = 0;
            for h in components {
                let a = r[h.index()];
                v.d.get_mut(j..j + a.n)?.copy_from_slice(&a.d[..a.n]);
                j += a.n;
            }
            v
        }
        E::Splat { size, value } => {
            let a = r[value.index()];
            V {
                d: [a.first(); 4],
                n: size as usize,
                ..a
            }
        }
        _ => return None,
    })
}
struct Frame {
    r: Vec<V>,
    local: Vec<V>,
    args: Vec<V>,
}
struct Shader {
    module: Module,
    frames: Vec<Frame>,
    constants: Vec<V>,
    entry: H<Function>,
    fields: Vec<V>,
    source: String,
}
fn compile(src: &str) -> Option<Shader> {
    if src.len() > 32768 {
        return None;
    }
    let mut code = String::from(src);
    code.push_str(PRELUDE);
    if src.contains("Uniforms") {
        code.push_str("@group(0) @binding(1) var<uniform> uniforms:Uniforms;")
    }
    code.push_str(
        "@fragment fn nsh_main(@location(0) uv:vec2f)->@location(0) vec4f {return shade(uv);}",
    );
    let m = naga::front::wgsl::parse_str(&code).ok()?;
    use naga::valid::*;
    Validator::new(ValidationFlags::all(), Capabilities::empty())
        .validate(&m)
        .ok()?;
    let entry = m
        .functions
        .iter()
        .find(|(_, f)| f.name.as_deref() == Some("shade"))?
        .0;
    let mut constants = Vec::new();
    for (_, e) in m.global_expressions.iter() {
        constants.push(construct(&m, e, &constants, &constants)?);
    }
    let mut frames = Vec::new();
    for (_, f) in m.functions.iter() {
        let mut r = vec![ZERO; f.expressions.len()];
        for (h, e) in f.expressions.iter() {
            if matches!(e, E::Literal(_) | E::Constant(_) | E::ZeroValue(_)) {
                r[h.index()] = construct(&m, e, &r, &constants)?;
            }
        }
        frames.push(Frame {
            r,
            local: vec![ZERO; f.local_variables.len()],
            args: vec![ZERO; f.arguments.len()],
        });
    }
    let mut fields = Vec::new();
    for (_, g) in m.global_variables.iter() {
        if g.name.as_deref() == Some("uniforms") {
            let TypeInner::Struct { ref members, .. } = m.types[g.ty].inner else {
                return None;
            };
            for field in members {
                fields.push(zero(&m, field.ty)?);
            }
        }
    }
    Some(Shader {
        module: m,
        entry,
        frames,
        fields,
        source: src.into(),
        constants,
    })
}
struct Env<'a> {
    m: &'a Module,
    constants: &'a [V],
    fields: &'a [V],
    nsh: [V; 5],
    fuel: u32,
}
fn binding(m: &Module, f: &Function, h: H<E>) -> Option<u32> {
    let E::GlobalVariable(g) = f.expressions[h] else {
        return None;
    };
    Some(m.global_variables[g].binding.as_ref()?.binding)
}
#[cfg(not(test))]
unsafe extern "C" {
    fn wgsl_sample(index: u32, x: f32, y: f32, out: *mut f32);
}
#[cfg(test)]
unsafe fn wgsl_sample(_: u32, _: f32, _: f32, _: *mut f32) {}
impl Frame {
    fn eval(&self, f: &Function, e: &E, env: &Env) -> Option<V> {
        let r = |h: H<E>| self.r[h.index()];
        let at = |base: H<E>, i: usize| match binding(env.m, f, base) {
            Some(0) => env.nsh.get(i).copied(),
            Some(1) => env.fields.get(i).copied(),
            _ => match f.expressions[base] {
                E::LocalVariable(h) => self.local[h.index()].lane_value(i),
                _ => r(base).lane_value(i),
            },
        };
        Some(match *e {
            E::Load { pointer } => match f.expressions[pointer] {
                E::LocalVariable(h) => self.local[h.index()],
                _ => r(pointer),
            },
            E::AccessIndex { base, index } => at(base, index as usize)?,
            E::Access { base, index } => at(base, r(index).index())?,
            E::Swizzle {
                size,
                vector,
                pattern,
            } => {
                let a = r(vector);
                V {
                    n: size as usize,
                    ..a
                }
                .map(|i| a.d[pattern[i] as usize])
            }
            E::Binary { op, left, right } => r(left).binary(op, r(right)),
            E::Unary { op, expr } => {
                let a = r(expr);
                a.map(|i| {
                    let x = a.d[i];
                    match op {
                        naga::UnaryOperator::Negate if a.k == K::Sint => {
                            sint((x.to_bits() as i32).wrapping_neg()).first()
                        }
                        naga::UnaryOperator::Negate => -x,
                        naga::UnaryOperator::LogicalNot => flag(x == 0.),
                        naga::UnaryOperator::BitwiseNot => f32::from_bits(!x.to_bits()),
                    }
                })
            }
            E::Select {
                condition,
                accept,
                reject,
            } => r(accept).map(|i| {
                if r(condition).lane(i) != 0. {
                    r(accept).lane(i)
                } else {
                    r(reject).lane(i)
                }
            }),
            E::Math {
                fun,
                arg,
                arg1,
                arg2,
                ..
            } => r(arg).math(
                fun,
                arg1.map(r).unwrap_or(ZERO),
                arg2.map(r).unwrap_or(ZERO),
            )?,
            E::As {
                expr,
                kind,
                convert,
            } => {
                let a = r(expr);
                V { k: kind, ..a }.map(|i| {
                    if convert.is_none()
                        || a.k == kind
                        || matches!((a.k, kind), (K::Sint, K::Uint) | (K::Uint, K::Sint))
                    {
                        return a.d[i];
                    }
                    let x = a.number(i);
                    match kind {
                        K::Uint => uint(x as u32).first(),
                        K::Sint => sint(x as i32).first(),
                        _ => x,
                    }
                })
            }
            E::Relational { fun, argument } => {
                let a = r(argument);
                let v = &a.d[..a.n];
                num(flag(match fun {
                    naga::RelationalFunction::All => !v.contains(&0.),
                    naga::RelationalFunction::Any => v.iter().any(|x| *x != 0.),
                    _ => return None,
                }))
            }
            E::ImageSample {
                image,
                coordinate,
                gather: None,
                offset: None,
                ..
            } => {
                let p = r(coordinate);
                let mut v = V { n: 4, ..ZERO };
                unsafe { wgsl_sample(binding(env.m, f, image)?, p.d[0], p.d[1], v.d.as_mut_ptr()) };
                v
            }
            _ => construct(env.m, e, &self.r, env.constants)?,
        })
    }
}
enum Flow {
    Next,
    Break,
    Continue,
    Return(V),
}
fn call(env: &mut Env, frames: &mut [Frame], h: H<Function>, depth: u32) -> Option<V> {
    let (prev, rest) = frames.split_at_mut(h.index());
    let frame = &mut rest[0];
    let f = &env.m.functions[h];
    for (i, e) in f.expressions.iter() {
        if let E::FunctionArgument(j) = *e {
            frame.r[i.index()] = frame.args[j as usize];
        }
    }
    for (i, local) in f.local_variables.iter() {
        frame.local[i.index()] = if let Some(h) = local.init {
            frame.r[h.index()]
        } else {
            zero(env.m, local.ty)?
        }
    }
    match run(env, prev, frame, f, &f.body, depth + 1)? {
        Flow::Return(v) => Some(v),
        Flow::Next => Some(ZERO),
        _ => None,
    }
}
fn run(
    env: &mut Env,
    prev: &mut [Frame],
    frame: &mut Frame,
    f: &Function,
    block: &Block,
    depth: u32,
) -> Option<Flow> {
    use Flow::*;
    if depth > 96 {
        return None;
    }
    env.fuel = env.fuel.checked_sub(1)?;
    for s in block.iter() {
        env.fuel = env.fuel.checked_sub(1)?;
        match *s {
            S::Emit(ref range) => {
                for h in range.clone() {
                    env.fuel = env.fuel.checked_sub(1)?;
                    frame.r[h.index()] = frame.eval(f, &f.expressions[h], env)?;
                }
            }
            S::Store { pointer, value } => {
                let v = frame.r[value.index()];
                let (p, i) = match f.expressions[pointer] {
                    E::AccessIndex { base, index } => (base, Some(index as usize)),
                    E::Access { base, index } => (base, Some(frame.r[index.index()].index())),
                    _ => (pointer, None),
                };
                let E::LocalVariable(h) = f.expressions[p] else {
                    return None;
                };
                let dst = &mut frame.local[h.index()];
                if let Some(index) = i {
                    *dst.d.get_mut(index)? = v.first()
                } else {
                    *dst = v
                }
            }
            S::Call {
                function,
                ref arguments,
                result,
            } => {
                for (dst, arg) in prev[function.index()].args.iter_mut().zip(arguments) {
                    *dst = frame.r[arg.index()];
                }
                let v = call(env, prev, function, depth)?;
                if let Some(h) = result {
                    frame.r[h.index()] = v
                }
            }
            S::If {
                condition,
                ref accept,
                ref reject,
            } => {
                let b = if frame.r[condition.index()].first() != 0. {
                    accept
                } else {
                    reject
                };
                match run(env, prev, frame, f, b, depth + 1)? {
                    Next => (),
                    other => return Some(other),
                }
            }
            S::Block(ref b) => match run(env, prev, frame, f, b, depth + 1)? {
                Next => (),
                other => return Some(other),
            },
            S::Loop {
                ref body,
                ref continuing,
                break_if,
            } => loop {
                match run(env, prev, frame, f, body, depth + 1)? {
                    Break => break,
                    Return(v) => return Some(Return(v)),
                    _ => (),
                }
                run(env, prev, frame, f, continuing, depth + 1)?;
                if break_if.is_some_and(|h| frame.r[h.index()].first() != 0.) {
                    break;
                }
            },
            S::Continue => return Some(Continue),
            S::Break => return Some(Break),
            S::Return { value } => {
                return Some(Return(value.map(|h| frame.r[h.index()]).unwrap_or(ZERO)));
            }
            _ => return None,
        }
    }
    Some(Next)
}
// Owned by a single libx window. The C++ rasterizer reuses the last parsed
// program across draws, updating only parameters and the captured textures.
struct Cache {
    shader: Shader,
    params: [V; 5],
    budget: u32,
}
#[unsafe(no_mangle)]
unsafe extern "C" fn wgsl_prepare(
    cache: *mut *mut Cache,
    src: *const c_char,
    args: *const f32,
    w: f32,
    h: f32,
) -> bool {
    let Ok(src) = unsafe { CStr::from_ptr(src) }.to_str() else {
        return false;
    };
    let ptr = unsafe { &mut *cache };
    if ptr.is_null() || unsafe { &**ptr }.shader.source != src {
        let Some(shader) = compile(src) else {
            return false;
        };
        if !ptr.is_null() {
            drop(unsafe { Box::from_raw(*ptr) })
        }
        *ptr = Box::into_raw(Box::new(Cache {
            shader,
            params: [ZERO; 5],
            budget: 0,
        }));
    }
    let c = unsafe { &mut **ptr };
    let args = unsafe { core::slice::from_raw_parts(args, 1026) };
    c.params = [
        V {
            n: 2,
            d: [w, h, 0., 0.],
            ..ZERO
        },
        num(args[0]),
        num(1.),
        num(args[1]),
        ZERO,
    ];
    let mut i = 2;
    for v in &mut c.shader.fields {
        for j in 0..v.n {
            let Some(&x) = args.get(i) else { return false };
            v.d[j] = match v.k {
                K::Sint => sint(x as i32).first(),
                K::Uint => uint(x as u32).first(),
                _ => x,
            };
            i += 1;
        }
    }
    c.budget = 200_000_000;
    true
}
#[unsafe(no_mangle)]
unsafe extern "C" fn wgsl_pixel(cache: *mut Cache, x: f32, y: f32, out: *mut f32) -> bool {
    let c = unsafe { &mut *cache };
    let s = &mut c.shader;
    let mut env = Env {
        m: &s.module,
        constants: &s.constants,
        fields: &s.fields,
        nsh: c.params,
        fuel: 65536.min(c.budget),
    };
    let initial = env.fuel;
    s.frames[s.entry.index()].args[0] = V {
        n: 2,
        d: [x, y, 0., 0.],
        ..ZERO
    };
    let Some(v) = call(&mut env, &mut s.frames, s.entry, 0) else {
        return false;
    };
    c.budget -= initial - env.fuel;
    unsafe { core::ptr::copy_nonoverlapping(v.d.as_ptr(), out, 4) };
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    fn run_pixel(source: &str) -> Option<[f32; 4]> {
        let src = CString::new(source).unwrap();
        let mut cache = core::ptr::null_mut();
        let mut out = [0.; 4];
        let mut args = [0.; 1026];
        args[2] = 0.25;
        unsafe {
            if !wgsl_prepare(&mut cache, src.as_ptr(), args.as_ptr(), 100., 100.) {
                return None;
            }
            let ok = wgsl_pixel(cache, 0.25, 0.75, out.as_mut_ptr());
            drop(Box::from_raw(cache));
            ok.then_some(out)
        }
    }
    #[test]
    fn dynamic_rgba() {
        assert_eq!(
            run_pixel(
                "
            struct Uniforms { bias: f32 }
            fn ramp(x:f32)->f32 {
                var t=0.0;
                for(var i=0;i<4;i++) { if(i==1){continue;} t+=x; }
                return t;
            }
            fn shade(uv:vec2f)->vec4f {
                return vec4f(uv.yx,ramp(uniforms.bias),nsh.size.x/100.);
            }
        "
            ),
            Some([0.75, 0.25, 0.75, 1.0])
        );
    }
    #[test]
    fn reject_invalid_or_unbounded() {
        assert!(run_pixel("fn shade(a:vec2f)->vec4f{return a;}").is_none());
        assert!(
            run_pixel("fn shade(a:vec2f)->vec4f{loop{if a.x>1.{break;}} return vec4f(0.);}")
                .is_none()
        );
    }
}
