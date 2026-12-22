// NSH WGSL uniform declarations define the same field order as shaders.py.
globalThis.makeShaders=({h,View,signal})=>{
  const start=Date.now();
  const read=v=>typeof v==="function"?v():v;
  function uniforms(p){
    const fields=p.source.replace(/\/\/[^\n]*|\/\*[\s\S]*?\*\//g,"").match(/struct\s+Uniforms\s*\{([^}]*)\}/);
    if(!fields)return [];
    function vector(key,v,n){
      if(n>=3 && typeof v==="string" && /^#[0-9a-f]{6}([0-9a-f]{2})?$/i.test(v))
        return (v.length===7?v+"ff":v).slice(1).match(/../g).slice(0,n).map(s=>parseInt(s,16)/255);
      const values=[v].flat(2).map(read);
      if(values.length!==n || !values.every(Number.isFinite))
        throw TypeError("Invalid shader uniform "+key);
      return values;
    }
    // Split members at top-level commas, retaining array<vec4f,N>.
    return fields[1].split(/,(?![^<>]*>)/).filter(field=>field.trim()).flatMap(field=>{
      const [key,raw]=field.trim().split(/\s*:\s*/);
      const ty=raw?.replace(/\s/g,"").replace(/<([fiu])32>/,"$1");
      const v=read(p.uniforms?.[key]);
      const array=/^array<vec4f,(\d+)u?>$/.exec(ty);
      if(array){
        const n=Number(array[1]);
        if(n<1||n>256||!Array.isArray(v)||v.length>n)throw TypeError("Invalid shader array "+key);
        return Array.from({length:n},(_,i)=>i<v.length?vector(key,read(v[i]),4):[0,0,0,0]).flat();
      }
      const mat=/^mat([234])x([234])f$/.exec(ty);
      return vector(key,v,mat?mat[1]*mat[2]:/^[fiu]32$/.test(ty)?1:Number(/^vec([234])[fiu]$/.exec(ty)?.[1]));
    });
  }
  function component(kind){
    return p=>{
      const transition=signal({value:p.value,time:-Infinity})();
      const age=Date.now()-start;
      if(p.value!==transition.value){transition.value=p.value;transition.time=age;}
      const progress=kind==="ShaderTransition"?Math.min(1,(age-transition.time)/(p.duration||300)):read(p.progress)??0;
      const tick=signal(0);
      tick(); // Transition progress and time uniforms depend on this clock.
      transition.moving=progress<1 && kind==="ShaderTransition";
      if(globalThis.nativeShader && (kind==="ShaderTransition" || p.source.includes("nsh.time")))
        setInterval(()=>{if(transition.moving||kind==="Shader")tick.update(n=>n+1);},80);
      const values=uniforms(p);
      const respond=e=>p.onResponderGrant?.({locationX:e.x,locationY:e.y});
      const pass=(box,radius)=>globalThis.nativeShader?.(p.source,...box,radius,
        1/(p.renderScale||1),age/1000,progress,...values);
      return h(View,{...p,onPress:p.onPress||(p.onResponderGrant?respond:undefined),
        __shader:{kind,pass}});
    };
  }
  return {Shader:component("Shader"),ShaderEffect:component("ShaderEffect"),
    ShaderTransition:component("ShaderTransition"),ScreenEffect:component("ScreenEffect")};
};
