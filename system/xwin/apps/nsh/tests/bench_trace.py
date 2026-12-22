"""Count work only in a diagnostic bench build. Never time this variant."""


def instrument(source, replace):
    def hook(before, after):
        nonlocal source
        source = replace(source, before, after)

    hook('globalThis.render=(w,h)=>{', '''globalThis.render=(w,h)=>{
      const oldNodes=new Set(nodes||[]);
      globalThis.__work={root:0,jsx:0,app:0,sidebarRows:0,layout:0,computed:0,nativeLayout:0,layoutRows:0,layoutBoxes:0,layoutFull:0,paintReuse:0};
      globalThis.__record=fn=>{
        __work.jsx++;
        if(fn.name==="SidebarRow")__work.sidebarRows++;
      };
      globalThis.__report=rows=>{
        __work.nodes=rows.length;
        __work.initialHit=+!!rows.initialHit;
        __work.retained=rows.filter(n=>oldNodes.has(n)).length;
        globalThis.__report=null;
      };''')
    hook('function visit(node,parent,available) {', '''function visit(node,parent,available) {
    if(parent===-1 && node===root)__work.root++;
    if(typeof node==="function" && node.name==="App")__work.app++;''')
    hook('visit(type(props),parent,available)', '(__record(type),visit(type(props),parent,available))')
    hook('visit(r.type(r.props),', 'visit((__record(r.type),r.type(r.props)),')
    if 'visit(r.type(),' in source:
        hook('visit(r.type(),', 'visit((r.type.name==="App" && __work.app++,r.type()),')
    hook('function layout(w,h,previous,pass) {', 'function layout(w,h,previous,pass) {__work.layout++;')
    hook('nativeLayout(w,h,rows)', '(__work.nativeLayout++,nativeLayout(w,h,rows))')
    if 'const result=nativeLayoutPatch(' in source:
        hook('const result=nativeLayoutPatch(w,h,pass,count,full,changes);',
             'const result=nativeLayoutPatch(w,h,pass,count,full,changes);'
             '__work.nativeLayout++;__work.layoutRows+=length;__work.layoutFull+=+full;'
             'if(result)__work.layoutBoxes+=result.length/5;')
    if 'const dense=nativeLayoutDense(' in source:
        hook('const dense=nativeLayoutDense(w,h,pass,keys,rows,base);',
             'const dense=nativeLayoutDense(w,h,pass,keys,rows,base);'
             '__work.nativeLayout++;__work.layoutFull+=+!base;'
             'if(dense){__work.layoutBoxes+=dense.changed;__work.layoutRows+=dense.submitted;}')
    if 'nodes.items.push(cached)' in source:
        # Count identity at the point of reuse, before diff can coalesce
        # equal but newly constructed tuples. A changed canvas emits a copy.
        # Direct slots mutate in place. Count the unchanged push itself,
        # since a rewritten slot can still retain its old object identity.
        anchor = "else nodes.items.push(cached);"
        expected = 2 if "function directWidget(" in source else 1
        if source.count(anchor) != expected:
            raise ValueError("Unexpected retained widget paths")
        source = source.replace(anchor, "else {nodes.items.push(cached);__work.paintReuse++;}")
    hook('state.value=state.f();', 'if(globalThis.__work)__work.computed++;state.value=state.f();')
    hook('if(labels){', '__report(nodes);if(labels){')
    return source
