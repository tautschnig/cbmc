"""Prototype: a sound type analysis of a Python module (abstract
interpretation over the AST), for the CBMC Python front end.

Abstract values are sets of type atoms:
  ('int',) ('float',) ('bool',) ('str',) ('None',) ('bytes',) ('complex',)
  ('list', site) ('tuple', site) ('dict', site) ('set', site)
  ('iter', site)          iterators, views, ranges, generator expressions
  ('gen', qual)           generator objects of a user function
  ('inst', cls)           instances of a user class
  ('func', qual)          user functions and lambdas
  ('bmeth', qual, cls)    a method bound to an instance of cls
  ('cmeth', qual, cls)    a classmethod bound to cls
  ('class', cls)          user classes
  ('module', name)        imported modules
  ('super', cls, selfq)   the result of super() in a method of cls
  ('builtin', name)       builtin functions and types
  ('bimeth', kind, name, desc)  a method of a builtin value
  ('any',)                anything: what the analysis does not follow

Containers are abstracted by allocation site; the contents of a site
are joined over every store through any alias (flow-insensitive heap).
Variables are flow-insensitive per scope (every assignment joins);
isinstance / is None tests narrow a local inside the guarded branch when
the branch does not assign it. Everything is an over-approximation: the
set of a value excludes only types the value cannot have.
"""

import ast
import sys

ANY = ('any',)
INT = ('int',)
FLOAT = ('float',)
BOOL = ('bool',)
STR = ('str',)
NONE = ('None',)
BYTES = ('bytes',)
COMPLEX = ('complex',)
SCALARS = {INT, FLOAT, BOOL, STR, NONE, BYTES, COMPLEX}
HEAPKINDS = ('list', 'tuple', 'dict', 'set', 'iter')

BUILTIN_NAMES = set(dir(__builtins__)) if isinstance(__builtins__, dict) is False \
    else set(__builtins__.keys())
import builtins as _b
BUILTIN_NAMES = set(dir(_b))

STR_TO_STR = {'lower', 'upper', 'strip', 'lstrip', 'rstrip', 'replace',
              'format', 'join', 'capitalize', 'title', 'swapcase', 'center',
              'ljust', 'rjust', 'zfill', 'casefold', 'expandtabs',
              'removeprefix', 'removesuffix', 'translate', 'format_map'}
STR_TO_INT = {'find', 'rfind', 'index', 'rindex', 'count'}
STR_TO_BOOL = {'startswith', 'endswith', 'isdigit', 'isalpha', 'isalnum',
               'isspace', 'islower', 'isupper', 'isnumeric', 'isdecimal',
               'isidentifier', 'istitle', 'isprintable', 'isascii'}
STR_TO_LIST = {'split', 'rsplit', 'splitlines'}
DUNDER_IMPLICIT = None  # every dunder method: params any (implicit calls)


class Obj:
    __slots__ = ('kind', 'elems', 'comps', 'keys', 'vals', 'rec', 'recok',
                 'escaped')

    def __init__(self, kind):
        self.kind = kind
        self.elems = set()
        self.comps = None      # tuple displays: a set per position
        self.keys = set()
        self.vals = set()
        self.rec = {}          # dict: constant str key -> set
        self.recok = True
        self.escaped = False


class Scope:
    def __init__(self, qual, node, parent, kind):
        self.qual = qual
        self.node = node
        self.parent = parent   # Scope or None
        self.kind = kind       # 'module', 'func', 'class', 'comp', 'lambda'
        self.locals = set()
        self.globals = set()
        self.nonlocals = set()
        self.params = []       # ordered positional params
        self.vararg = None
        self.kwonly = []
        self.kwarg = None
        self.is_gen = False
        self.is_async = False
        self.cls = None        # class name when a method
        self.decorators = []
        self.opaque = False    # a decorator we do not model: calls are any
        self.mkind = None      # 'static', 'class', 'property' or None
        self.decorated = False  # decorators applied to its value


class ClassInfo:
    def __init__(self, name, node):
        self.name = name
        self.node = node
        self.bases = []        # user class names
        self.opaque_base = False
        self.methods = {}      # name -> qual
        self.attrs = {}        # class-body data attribute -> set
        self.fields = {}       # instance attribute -> set
        self.escaped = False
        self.dataclass = False
        self.dc_fields = []    # (name, default node or None)


def walk_no_scopes(node):
    """The nodes of node's body, not entering nested functions, lambdas,
    classes or comprehensions."""
    stack = list(ast.iter_child_nodes(node))
    while stack:
        n = stack.pop()
        yield n
        if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef, ast.Lambda,
                          ast.ClassDef, ast.ListComp, ast.SetComp,
                          ast.DictComp, ast.GeneratorExp)):
            continue
        stack.extend(ast.iter_child_nodes(n))


def bound_names(target, out):
    if isinstance(target, ast.Name):
        out.add(target.id)
    elif isinstance(target, (ast.Tuple, ast.List)):
        for e in target.elts:
            bound_names(e, out)
    elif isinstance(target, ast.Starred):
        bound_names(target.value, out)


class Analysis:
    def __init__(self, tree, src_name='<prog>'):
        self.tree = tree
        self.scopes = {}       # qual -> Scope
        self.scope_of_node = {}
        self.classes = {}      # name -> ClassInfo
        self.vars = {}         # (qual, name) -> set
        self.heap = {}         # site -> Obj
        self.returns = {}      # qual -> set
        self.yields = {}       # qual -> set
        self.fescaped = set()  # quals whose params are any
        self.exprs = {}        # id(node) -> set
        self.nodes = {}        # id(node) -> node
        self.changed = False
        self.dynamic_attrs = False
        self.prepass()

    # ---------------------------------------------------------------
    # scopes
    def prepass(self):
        mod = Scope('M', self.tree, None, 'module')
        self.scopes['M'] = mod
        self.scope_of_node[id(self.tree)] = mod
        self.collect(self.tree, mod)
        for n in ast.walk(self.tree):
            if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and \
                    n.func.id in ('setattr', 'delattr', 'vars', 'globals',
                                  'locals', 'eval', 'exec', '__import__'):
                self.dynamic_attrs = True
            if isinstance(n, ast.Attribute) and n.attr in ('__dict__',
                                                           '__class__',
                                                           '__setattr__'):
                self.dynamic_attrs = True

    def new_scope(self, node, parent, kind, name):
        q = '%s.%s@%d:%d' % (parent.qual, name, getattr(node, 'lineno', 0),
                             getattr(node, 'col_offset', 0))
        s = Scope(q, node, parent, kind)
        self.scopes[q] = s
        self.scope_of_node[id(node)] = s
        return s

    def collect(self, node, scope):
        """Record the names node's body binds in scope, and the nested
        scopes."""
        body_nodes = list(walk_no_scopes(node)) if not isinstance(
            node, ast.Lambda) else list(walk_no_scopes(node))
        for n in body_nodes:
            if isinstance(n, ast.Global):
                scope.globals.update(n.names)
            elif isinstance(n, ast.Nonlocal):
                scope.nonlocals.update(n.names)
        for n in body_nodes:
            if isinstance(n, ast.Name) and isinstance(n.ctx, (ast.Store,
                                                              ast.Del)):
                scope.locals.add(n.id)
            elif isinstance(n, ast.ExceptHandler) and n.name:
                scope.locals.add(n.name)
            elif isinstance(n, (ast.Import, ast.ImportFrom)):
                for a in n.names:
                    nm = a.asname or a.name.split('.')[0]
                    if nm != '*':
                        scope.locals.add(nm)
            elif isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef,
                                ast.ClassDef)):
                scope.locals.add(n.name)
            elif isinstance(n, (ast.Yield, ast.YieldFrom)):
                scope.is_gen = True
            elif isinstance(n, ast.NamedExpr):
                pass  # bound in the enclosing function scope below
        # walrus targets inside comprehensions belong to this scope too
        for n in ast.walk(node):
            if isinstance(n, ast.NamedExpr) and self.owner_of_walrus(
                    node, n):
                scope.locals.add(n.target.id)
        scope.locals -= scope.globals
        scope.locals -= scope.nonlocals
        # nested scopes
        for n in body_nodes:
            if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef)):
                s = self.new_scope(n, scope, 'func', n.name)
                s.is_async = isinstance(n, ast.AsyncFunctionDef)
                a = n.args
                s.params = [p.arg for p in a.posonlyargs + a.args]
                s.vararg = a.vararg.arg if a.vararg else None
                s.kwonly = [p.arg for p in a.kwonlyargs]
                s.kwarg = a.kwarg.arg if a.kwarg else None
                s.locals.update(s.params + s.kwonly)
                if s.vararg:
                    s.locals.add(s.vararg)
                if s.kwarg:
                    s.locals.add(s.kwarg)
                if scope.kind == 'class':
                    s.cls = scope.cls
                for d in n.decorator_list:
                    dn = d.id if isinstance(d, ast.Name) else (
                        d.attr if isinstance(d, ast.Attribute) else None)
                    if dn == 'staticmethod':
                        s.mkind = 'static'
                    elif dn == 'classmethod':
                        s.mkind = 'class'
                    elif dn == 'property':
                        s.mkind = 'property'
                    elif isinstance(d, ast.Attribute) and d.attr in (
                            'setter', 'deleter'):
                        s.mkind = 'setter'
                    elif scope.kind == 'class':
                        s.opaque = True
                    else:
                        s.decorated = True
                self.collect(n, s)
            elif isinstance(n, ast.Lambda):
                s = self.new_scope(n, scope, 'lambda', 'lambda')
                a = n.args
                s.params = [p.arg for p in a.posonlyargs + a.args]
                s.vararg = a.vararg.arg if a.vararg else None
                s.kwonly = [p.arg for p in a.kwonlyargs]
                s.kwarg = a.kwarg.arg if a.kwarg else None
                s.locals.update(s.params + s.kwonly)
                self.collect(n, s)
            elif isinstance(n, ast.ClassDef):
                s = self.new_scope(n, scope, 'class', n.name)
                s.cls = n.name
                ci = self.classes.get(n.name)
                if ci is None:
                    ci = ClassInfo(n.name, n)
                    self.classes[n.name] = ci
                else:
                    ci.escaped = True  # redefined: keep it simple
                for b in n.bases:
                    if isinstance(b, ast.Name) and b.id == 'object':
                        continue
                    if isinstance(b, ast.Name):
                        ci.bases.append(b.id)
                    else:
                        ci.opaque_base = True
                if n.keywords:
                    ci.opaque_base = True
                for d in n.decorator_list:
                    dn = d.id if isinstance(d, ast.Name) else (
                        d.attr if isinstance(d, ast.Attribute) else (
                            (d.func.id if isinstance(d.func, ast.Name) else
                             d.func.attr if isinstance(d.func, ast.Attribute)
                             else None) if isinstance(d, ast.Call) else None))
                    if dn == 'dataclass':
                        ci.dataclass = True
                        if isinstance(d, ast.Call) and d.keywords:
                            pass
                    else:
                        ci.opaque_base = True
                for st in n.body:
                    if isinstance(st, ast.AnnAssign) and isinstance(
                            st.target, ast.Name):
                        ci.dc_fields.append((st.target.id, st.value))
                self.collect(n, s)
                for st in n.body:
                    if isinstance(st, (ast.FunctionDef,
                                       ast.AsyncFunctionDef)):
                        ci.methods[st.name] = self.scope_of_node[id(st)].qual
            elif isinstance(n, (ast.ListComp, ast.SetComp, ast.DictComp,
                                ast.GeneratorExp)):
                s = self.new_scope(n, scope, 'comp', 'comp')
                for g in n.generators:
                    bound_names(g.target, s.locals)
                self.collect_comp(n, s)

    def collect_comp(self, n, s):
        for g in n.generators:
            for sub in [g.iter] + g.ifs:
                self.collect_expr_scopes(sub, s)
        for sub in ([n.key, n.value] if isinstance(n, ast.DictComp) else
                    [n.elt]):
            self.collect_expr_scopes(sub, s)

    def collect_expr_scopes(self, e, scope):
        for n in [e] + list(walk_no_scopes(e)):
            if isinstance(n, ast.Lambda):
                s = self.new_scope(n, scope, 'lambda', 'lambda')
                a = n.args
                s.params = [p.arg for p in a.posonlyargs + a.args]
                s.vararg = a.vararg.arg if a.vararg else None
                s.kwonly = [p.arg for p in a.kwonlyargs]
                s.kwarg = a.kwarg.arg if a.kwarg else None
                s.locals.update(s.params + s.kwonly)
                self.collect(n, s)
            elif isinstance(n, (ast.ListComp, ast.SetComp, ast.DictComp,
                                ast.GeneratorExp)):
                s = self.new_scope(n, scope, 'comp', 'comp')
                for g in n.generators:
                    bound_names(g.target, s.locals)
                self.collect_comp(n, s)

    def owner_of_walrus(self, node, w):
        # the walrus binds in node's scope when node is the nearest
        # enclosing function / module (comprehensions do not own it)
        return False  # handled when evaluating (resolve_store)

    # ---------------------------------------------------------------
    # name resolution
    def resolve(self, scope, name, store=False):
        """The variable key a name refers to, or ('builtin', name)."""
        s = scope
        if store:
            if name in s.globals:
                return ('M', name)
            if name in s.nonlocals:
                p = s.parent
                while p is not None:
                    if p.kind in ('func', 'lambda') and name in p.locals:
                        return (p.qual, name)
                    p = p.parent
                return ('M', name)
            if s.kind == 'comp' and name not in s.locals:
                # a walrus in a comprehension binds in the enclosing
                # function or module
                p = s
                while p.kind == 'comp':
                    p = p.parent
                return self.resolve(p, name, True)
            return (s.qual, name)
        while s is not None:
            if name in s.globals:
                return ('M', name) if name in self.scopes['M'].locals \
                    else ('builtin', name)
            if name not in s.nonlocals and name in s.locals:
                return (s.qual, name)
            s = s.parent
            # an enclosing class body is not a scope of what it contains
            while s is not None and s.kind == 'class':
                s = s.parent
        return ('builtin', name)

    # ---------------------------------------------------------------
    # lattice helpers
    def getvar(self, key):
        return self.vars.setdefault(key, set())

    def join_into(self, target, values):
        before = len(target)
        target |= values
        if len(target) != before:
            self.changed = True

    def obj(self, site, kind):
        o = self.heap.get(site)
        if o is None:
            o = Obj(kind)
            self.heap[site] = o
            self.changed = True
        return o

    def site_of(self, node, tag=''):
        return '%s%d:%d:%s' % (type(node).__name__[0], node.lineno,
                               node.col_offset, tag)

    def add_elems(self, o, values):
        if o.escaped:
            self.escape(values)
            values = values | {ANY}
        self.join_into(o.elems, values)

    def escape(self, values, seen=None):
        """values reach code we do not follow: their contents may become
        anything, and functions in them may be called with anything."""
        if seen is None:
            seen = set()
        for d in list(values):
            if d in seen:
                continue
            seen.add(d)
            k = d[0]
            if k in HEAPKINDS:
                o = self.heap.get(d[1])
                if o is None:
                    continue
                if not o.escaped:
                    o.escaped = True
                    self.changed = True
                inner = set(o.elems) | o.keys | o.vals
                for v in o.rec.values():
                    inner |= v
                if o.comps:
                    for c in o.comps:
                        inner |= c
                for target in (o.elems, o.keys, o.vals):
                    self.join_into(target, {ANY})
                for v in o.rec.values():
                    self.join_into(v, {ANY})
                if o.comps:
                    for c in o.comps:
                        self.join_into(c, {ANY})
                self.escape(inner, seen)
            elif k == 'inst':
                ci = self.classes.get(d[1])
                if ci is not None and not ci.escaped:
                    ci.escaped = True
                    self.changed = True
                    inner = set()
                    for v in ci.fields.values():
                        inner |= v
                    self.escape(inner, seen)
                    for q in ci.methods.values():
                        self.escape_func(q)
            elif k == 'class':
                ci = self.classes.get(d[1])
                if ci is not None:
                    self.escape({('inst', d[1])}, seen)
            elif k in ('func', 'bmeth', 'cmeth'):
                self.escape_func(d[1])
            elif k == 'gen':
                self.escape(self.yields.get(d[1], set()), seen)
            elif k == 'bimeth':
                self.escape({d[3]}, seen)

    def escape_func(self, q):
        if q not in self.fescaped:
            self.fescaped.add(q)
            self.changed = True
            self.escape(self.returns.get(q, set()))

    # ---------------------------------------------------------------
    # class helpers
    def mro(self, cname):
        out, todo = [], [cname]
        while todo:
            c = todo.pop(0)
            if c in out:
                continue
            out.append(c)
            ci = self.classes.get(c)
            if ci is not None:
                todo.extend(ci.bases)
        return out

    def class_opaque(self, cname):
        for c in self.mro(cname):
            ci = self.classes.get(c)
            if ci is None or ci.opaque_base or ci.escaped:
                return True
            if set(ci.methods) & {'__getattr__', '__getattribute__',
                                  '__setattr__', '__delattr__', '__new__'}:
                return True
        return self.dynamic_attrs

    def unknown_base(self, cname):
        for c in self.mro(cname):
            ci = self.classes.get(c)
            if ci is None or ci.opaque_base or '__new__' in ci.methods:
                return True
        return False

    def subclasses(self, cname):
        return [c for c in self.classes if cname in self.mro(c)]

    def lookup_method(self, cname, name, after=None):
        m = self.mro(cname)
        if after is not None and after in m:
            m = m[m.index(after) + 1:]
        for c in m:
            ci = self.classes.get(c)
            if ci is None:
                return None
            if name in ci.methods:
                return ci.methods[name]
        return None

    def lookup_class_attr(self, cname, name):
        for c in self.mro(cname):
            ci = self.classes.get(c)
            if ci is None:
                return None
            if name in ci.attrs:
                return ci.attrs[name]
        return None

    def defines(self, cname, name):
        for c in self.mro(cname):
            ci = self.classes.get(c)
            if ci is None:
                return True
            if name in ci.methods or name in ci.attrs:
                return True
        return False

    # ---------------------------------------------------------------
    # the fixpoint
    def run(self, max_iter=60):
        mod = self.scopes['M']
        for it in range(max_iter):
            self.changed = False
            self.exec_body(self.tree.body, Ctx(mod))
            for q, s in list(self.scopes.items()):
                if s.kind == 'func':
                    self.exec_function(s)
            if not self.changed:
                return it + 1
        raise RuntimeError('no fixpoint')

    def exec_function(self, s):
        node = s.node
        ctx = Ctx(s)
        # parameters: methods' self holds the class and its subclasses;
        # functions that escape, dunders and opaque ones take anything
        dunder = node.name.startswith('__') and node.name.endswith('__')
        anyp = (s.qual in self.fescaped or s.opaque or s.is_async or
                (dunder and node.name not in ('__init__',)) or
                s.mkind == 'setter')
        allp = s.params + s.kwonly
        if s.cls is not None and s.params and s.mkind != 'static':
            first = s.params[0]
            v = self.getvar((s.qual, first))
            if s.mkind == 'class':
                self.join_into(v, {('class', c) for c in
                                   self.subclasses(s.cls)})
            else:
                self.join_into(v, {('inst', c) for c in
                                   self.subclasses(s.cls)})
            allp = allp[1:] if s.params[0] == first else allp
            if s.cls is not None and self.class_opaque(s.cls):
                anyp = True
        if anyp:
            for p in allp:
                self.join_into(self.getvar((s.qual, p)), {ANY})
        if s.vararg:
            site = 'va:' + s.qual
            o = self.obj(site, 'tuple')
            if anyp:
                self.add_elems(o, {ANY})
            self.join_into(self.getvar((s.qual, s.vararg)), {('tuple', site)})
        if s.kwarg:
            site = 'kw:' + s.qual
            o = self.obj(site, 'dict')
            o.recok = False
            self.join_into(o.keys, {STR})
            if anyp:
                self.join_into(o.vals, {ANY})
            self.join_into(self.getvar((s.qual, s.kwarg)), {('dict', site)})
        self.exec_body(node.body, ctx)
        ret = self.returns.setdefault(s.qual, set())
        if may_fall_through(node.body):
            self.join_into(ret, {NONE})
        if s.qual in self.fescaped:
            self.escape(ret)

    def exec_body(self, stmts, ctx):
        for st in stmts:
            self.exec_stmt(st, ctx)

    # ---------------------------------------------------------------
    # statements
    def exec_stmt(self, st, ctx):
        T = type(st)
        if T in (ast.FunctionDef, ast.AsyncFunctionDef):
            s = self.scope_of_node[id(st)]
            for d in st.args.defaults + [x for x in st.args.kw_defaults
                                         if x is not None]:
                self.ev(d, ctx)
            # defaults reach their params
            a = st.args
            pos = a.posonlyargs + a.args
            for p, d in zip(pos[len(pos) - len(a.defaults):], a.defaults):
                self.join_into(self.getvar((s.qual, p.arg)),
                               self.exprs.get(id(d), set()))
            for p, d in zip(a.kwonlyargs, a.kw_defaults):
                if d is not None:
                    self.join_into(self.getvar((s.qual, p.arg)),
                                   self.exprs.get(id(d), set()))
            decs = [self.ev(d, ctx) for d in st.decorator_list]
            val = {('func', s.qual)}
            if s.opaque or s.mkind is not None:
                # a property, staticmethod or classmethod object, or what
                # an unknown decorator made
                val = {ANY}
            if s.opaque:
                self.escape_func(s.qual)
            elif s.decorated:
                # PLR 8.7: the name is bound to the result of applying the
                # decorators, innermost first
                for dv in reversed(decs):
                    nv = set()
                    for d in dv:
                        nv |= self.call_desc(d, [val], {}, ctx, st)
                    val = nv
            if ctx.scope.kind == 'class':
                ci = self.classes[ctx.scope.cls]
                if s.mkind == 'property':
                    pass
            self.store_name(st.name, val, ctx)
        elif T is ast.ClassDef:
            s = self.scope_of_node[id(st)]
            for b in st.bases:
                self.ev(b, ctx)
            for d in st.decorator_list:
                self.ev(d, ctx)
            cctx = Ctx(s)
            ci = self.classes[st.name]
            for sub in st.body:
                self.exec_stmt(sub, cctx)
                if isinstance(sub, ast.Assign):
                    for t in sub.targets:
                        if isinstance(t, ast.Name):
                            self.join_into(ci.attrs.setdefault(t.id, set()),
                                           self.exprs.get(id(sub.value),
                                                          set()))
                elif isinstance(sub, ast.AnnAssign) and isinstance(
                        sub.target, ast.Name) and sub.value is not None:
                    self.join_into(ci.attrs.setdefault(sub.target.id, set()),
                                   self.exprs.get(id(sub.value), set()))
            # every other name the class body binds (nested classes,
            # imports, loop variables) is a class attribute too
            for nm in s.locals:
                if nm in ci.methods:
                    continue
                v = self.vars.get((s.qual, nm))
                if v:
                    self.join_into(ci.attrs.setdefault(nm, set()), v)
            self.store_name(st.name, {('class', st.name)}, ctx)
        elif T is ast.Return:
            v = self.ev(st.value, ctx) if st.value is not None else {NONE}
            q = self.func_qual(ctx)
            if q is not None:
                self.join_into(self.returns.setdefault(q, set()), v)
        elif T is ast.Assign:
            v = self.ev(st.value, ctx)
            for t in st.targets:
                self.assign(t, v, ctx, st.value)
        elif T is ast.AnnAssign:
            if st.value is not None:
                v = self.ev(st.value, ctx)
                self.assign(st.target, v, ctx, st.value)
        elif T is ast.AugAssign:
            cur = self.ev_target_read(st.target, ctx)
            v = self.ev(st.value, ctx)
            if isinstance(st.op, ast.Add) and any(d[0] == 'list'
                                                  for d in cur):
                # list += iterable extends the list in place
                for d in cur:
                    if d[0] == 'list':
                        self.add_elems(self.heap[d[1]], self.iter_elems(v))
            r = self.binop(st.op, cur, v, st)
            self.assign(st.target, r, ctx, None)
        elif T in (ast.For, ast.AsyncFor):
            it = self.ev(st.iter, ctx)
            el = self.iter_elems(it) if T is ast.For else {ANY}
            self.assign(st.target, el, ctx, None)
            self.exec_body(st.body, ctx)
            self.exec_body(st.orelse, ctx)
        elif T is ast.While:
            self.ev(st.test, ctx)
            bctx, ectx = self.narrow(st.test, ctx, st.body, st.orelse)
            self.exec_body(st.body, bctx)
            self.exec_body(st.orelse, ectx)
        elif T is ast.If:
            self.ev(st.test, ctx)
            bctx, ectx = self.narrow(st.test, ctx, st.body, st.orelse)
            self.exec_body(st.body, bctx)
            self.exec_body(st.orelse, ectx)
        elif T in (ast.With, ast.AsyncWith):
            for item in st.items:
                v = self.ev(item.context_expr, ctx)
                if item.optional_vars is not None:
                    ent = set()
                    for d in v:
                        if d[0] == 'inst' and not self.class_opaque(d[1]):
                            q = self.lookup_method(d[1], '__enter__')
                            if q is not None:
                                self.call_func(q, [{d}], {}, ctx, st)
                                ent |= self.returns.get(q, set())
                                continue
                        ent.add(ANY)
                    self.escape(v - {d for d in v if d[0] == 'inst'})
                    self.assign(item.optional_vars, ent, ctx, None)
            self.exec_body(st.body, ctx)
        elif T in (ast.Try, getattr(ast, 'TryStar', ast.Try)):
            self.exec_body(st.body, ctx)
            for h in st.handlers:
                if h.type is not None:
                    self.ev(h.type, ctx)
                if h.name:
                    self.store_name(h.name, {ANY}, ctx)
                self.exec_body(h.body, ctx)
            self.exec_body(st.orelse, ctx)
            self.exec_body(st.finalbody, ctx)
        elif T is ast.Expr:
            self.ev(st.value, ctx)
        elif T is ast.Assert:
            self.ev(st.test, ctx)
            if st.msg is not None:
                self.ev(st.msg, ctx)
        elif T is ast.Raise:
            if st.exc is not None:
                self.escape(self.ev(st.exc, ctx))
            if st.cause is not None:
                self.ev(st.cause, ctx)
        elif T is ast.Delete:
            for t in st.targets:
                if not isinstance(t, ast.Name):
                    self.ev_target_read(t, ctx)
        elif T is ast.Import:
            for a in st.names:
                nm = a.asname or a.name.split('.')[0]
                self.store_name(nm, {('module', a.name)}, ctx)
        elif T is ast.ImportFrom:
            for a in st.names:
                if a.name == '*':
                    self.dynamic_attrs = True
                    continue
                self.store_name(a.asname or a.name, {ANY}, ctx)
        elif T is getattr(ast, 'Match', None):
            v = self.ev(st.subject, ctx)
            for c in st.cases:
                for n in ast.walk(c.pattern):
                    if isinstance(n, (ast.MatchAs, ast.MatchStar)) and \
                            n.name:
                        self.store_name(n.name, {ANY}, ctx)
                    if isinstance(n, ast.MatchMapping) and n.rest:
                        self.store_name(n.rest, {ANY}, ctx)
                if c.guard is not None:
                    self.ev(c.guard, ctx)
                self.exec_body(c.body, ctx)
        elif T in (ast.Pass, ast.Break, ast.Continue, ast.Global,
                   ast.Nonlocal):
            pass
        else:
            # an unknown statement: what it binds is anything
            for n in ast.walk(st):
                if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store):
                    self.store_name(n.id, {ANY}, ctx)

    def func_qual(self, ctx):
        s = ctx.scope
        while s is not None and s.kind not in ('func', 'lambda'):
            s = s.parent
        return s.qual if s is not None else None

    # ---------------------------------------------------------------
    # assignment
    def store_name(self, name, v, ctx):
        key = self.resolve(ctx.scope, name, store=True)
        self.join_into(self.getvar(key), v)

    def assign(self, t, v, ctx, value_node):
        T = type(t)
        if T is ast.Name:
            self.store_name(t.id, v, ctx)
        elif T in (ast.Tuple, ast.List):
            n = len(t.elts)
            star = [i for i, e in enumerate(t.elts)
                    if isinstance(e, ast.Starred)]
            for i, e in enumerate(t.elts):
                if isinstance(e, ast.Starred):
                    site = self.site_of(e, 'star')
                    o = self.obj(site, 'list')
                    self.add_elems(o, self.iter_elems(v))
                    self.assign(e.value, {('list', site)}, ctx, None)
                else:
                    self.assign(e, self.item_at(v, i, n, bool(star)), ctx,
                                None)
        elif T is ast.Attribute:
            base = self.ev(t.value, ctx)
            self.store_attr(base, t.attr, v)
        elif T is ast.Subscript:
            base = self.ev(t.value, ctx)
            key = self.ev(t.slice, ctx)
            self.store_item(base, t.slice, key, v)
        elif T is ast.Starred:
            self.assign(t.value, v, ctx, None)

    def item_at(self, v, i, n, starred):
        """The i-th item of unpacking v into n targets."""
        out = set()
        for d in v:
            if d[0] == 'tuple':
                o = self.heap[d[1]]
                if o.comps is not None and len(o.comps) == n and \
                        not starred:
                    out |= o.comps[i]
                else:
                    out |= self.iter_elems({d})
            else:
                out |= self.iter_elems({d})
        return out

    def store_attr(self, base, attr, v):
        for d in base:
            if d[0] == 'inst':
                ci = self.classes.get(d[1])
                if ci is None:
                    continue
                if self.class_opaque(d[1]):
                    self.escape(v)
                # a property setter: the setter takes anything
                self.join_into(ci.fields.setdefault(attr, set()), v)
            elif d[0] == 'class':
                ci = self.classes.get(d[1])
                if ci is not None:
                    self.join_into(ci.attrs.setdefault(attr, set()), v)
            else:
                self.escape(v)

    def store_item(self, base, key_node, key, v):
        for d in base:
            k = d[0]
            if k == 'list':
                o = self.heap[d[1]]
                if isinstance(key_node, ast.Slice):
                    self.add_elems(o, self.iter_elems(v))
                else:
                    self.add_elems(o, v)
            elif k == 'dict':
                o = self.heap[d[1]]
                if o.escaped:
                    self.escape(v | key)
                self.join_into(o.keys, key)
                self.join_into(o.vals, v)
                c = const_str(key_node)
                if c is not None and o.recok:
                    self.join_into(o.rec.setdefault(c, set()), v)
                elif o.recok:
                    o.recok = False
                    self.changed = True
            elif k == 'inst':
                q = None if self.class_opaque(d[1]) else \
                    self.lookup_method(d[1], '__setitem__')
                if q is None:
                    self.escape(v | key)
            else:
                self.escape(v | key)

    def ev_target_read(self, t, ctx):
        if isinstance(t, ast.Name):
            return self.ev_name_load(t, ctx)
        return self.ev(t, ctx)

    # ---------------------------------------------------------------
    # narrowing
    def narrow(self, test, ctx, body, orelse):
        """Contexts for the branches of a test: a local the branch does not
        assign keeps the tested type there."""
        pos, neg = {}, {}
        self.narrow_facts(test, pos, neg)
        return (self.narrowed(ctx, pos, body),
                self.narrowed(ctx, neg, orelse))

    def narrowed(self, ctx, facts, stmts):
        if not facts:
            return ctx
        assigned = set()
        for st in stmts:
            for n in ast.walk(st):
                if isinstance(n, ast.Name) and isinstance(n.ctx, (
                        ast.Store, ast.Del)):
                    assigned.add(n.id)
                elif isinstance(n, ast.NamedExpr):
                    assigned.add(n.target.id)
        nw = dict(ctx.narrow)
        for name, f in facts.items():
            if name in assigned or not self.narrowable(ctx.scope, name):
                continue
            nw[name] = f if name not in nw else compose(nw[name], f)
        return Ctx(ctx.scope, nw)

    def narrowable(self, scope, name):
        if scope.kind not in ('func', 'lambda', 'comp'):
            return False
        if name not in scope.locals:
            return False
        # not rebound by a nested function (nonlocal)
        for s in self.scopes.values():
            p = s.parent
            while p is not None:
                if p is scope and name in s.nonlocals:
                    return False
                p = p.parent
        return True

    def narrow_facts(self, test, pos, neg):
        if isinstance(test, ast.UnaryOp) and isinstance(test.op, ast.Not):
            self.narrow_facts(test.operand, neg, pos)
            return
        if isinstance(test, ast.BoolOp) and isinstance(test.op, ast.And):
            for v in test.values:
                p = {}
                self.narrow_facts(v, p, {})
                for k, f in p.items():
                    pos[k] = compose(pos[k], f) if k in pos else f
            return
        if isinstance(test, ast.Call) and isinstance(test.func, ast.Name) \
                and test.func.id == 'isinstance' and len(test.args) == 2 \
                and isinstance(test.args[0], ast.Name):
            classes = type_names(test.args[1])
            if classes is not None:
                nm = test.args[0].id
                pos[nm] = ('isinst', classes, True)
                neg[nm] = ('isinst', classes, False)
            return
        if isinstance(test, ast.Compare) and len(test.ops) == 1 and \
                isinstance(test.left, ast.Name) and \
                isinstance(test.comparators[0], ast.Constant) and \
                test.comparators[0].value is None:
            nm = test.left.id
            if isinstance(test.ops[0], ast.Is):
                pos[nm] = ('none', True)
                neg[nm] = ('none', False)
            elif isinstance(test.ops[0], ast.IsNot):
                pos[nm] = ('none', False)
                neg[nm] = ('none', True)
            return
        if isinstance(test, ast.Name):
            # a true value is not None
            pos[test.id] = ('none', False)

    def apply_fact(self, v, f):
        if f[0] == 'none':
            if f[1]:
                return {NONE} if (NONE in v or ANY in v) else set()
            return {d for d in v if d != NONE}
        if f[0] == 'isinst':
            classes, want = f[1], f[2]
            out = set()
            for d in v:
                if d == ANY:
                    # an unknown value passing isinstance(x, scalar types)
                    # is one of them; anything else stays unknown
                    if want and all(isinstance(BUILTIN_CLASS_DESC.get(c),
                                               tuple) for c in classes):
                        for c in classes:
                            out.add(BUILTIN_CLASS_DESC[c])
                            if c == 'int':
                                out.add(BOOL)
                    else:
                        out.add(ANY)
                    continue
                m = matches_class(d, classes, self)
                if m is None or m == want:
                    out.add(d)
            return out
        if f[0] == 'and':
            return self.apply_fact(self.apply_fact(v, f[1]), f[2])
        return v

    # ---------------------------------------------------------------
    # expressions
    def ev(self, e, ctx):
        r = self.ev_inner(e, ctx)
        rec = self.exprs.setdefault(id(e), set())
        self.nodes[id(e)] = e
        if not r <= rec:
            rec |= r
        return r

    def ev_name_load(self, e, ctx):
        key = self.resolve(ctx.scope, e.id)
        if key[0] == 'builtin':
            if e.id in self.classes:
                return {('class', e.id)}
            if e.id in ('__name__', '__qualname__'):
                return {STR}
            if e.id in NONDET:
                return {('builtin', e.id)}
            if e.id in BUILTIN_NAMES and callable(getattr(_b, e.id, None)):
                return {('builtin', e.id)}
            return {ANY}
        v = set(self.getvar(key))
        if key[0] == 'M' and self.dynamic_attrs:
            v.add(ANY)
        f = ctx.narrow.get(e.id)
        if f is not None and key[0] == ctx.scope.qual:
            v = self.apply_fact(v, f)
        return v

    def ev_inner(self, e, ctx):
        T = type(e)
        if T is ast.Constant:
            c = e.value
            if c is None:
                return {NONE}
            if isinstance(c, bool):
                return {BOOL}
            if isinstance(c, int):
                return {INT}
            if isinstance(c, float):
                return {FLOAT}
            if isinstance(c, str):
                return {STR}
            if isinstance(c, bytes):
                return {BYTES}
            if isinstance(c, complex):
                return {COMPLEX}
            return {ANY}
        if T is ast.Name:
            return self.ev_name_load(e, ctx)
        if T is ast.JoinedStr:
            for v in e.values:
                self.ev(v, ctx)
            return {STR}
        if T is ast.FormattedValue:
            self.ev(e.value, ctx)
            if e.format_spec is not None:
                self.ev(e.format_spec, ctx)
            return {STR}
        if T in (ast.List, ast.Tuple, ast.Set):
            kind = {ast.List: 'list', ast.Tuple: 'tuple', ast.Set: 'set'}[T]
            site = self.site_of(e)
            o = self.obj(site, kind)
            comps = []
            starred = False
            for x in e.elts:
                if isinstance(x, ast.Starred):
                    starred = True
                    v = self.iter_elems(self.ev(x.value, ctx))
                else:
                    v = self.ev(x, ctx)
                comps.append(v)
                self.add_elems(o, v)
            if kind == 'tuple' and not starred:
                if o.comps is None:
                    o.comps = [set() for _ in comps]
                    self.changed = True
                for c, v in zip(o.comps, comps):
                    self.join_into(c, v)
            return {(kind, site)}
        if T is ast.Dict:
            site = self.site_of(e)
            o = self.obj(site, 'dict')
            for k, v in zip(e.keys, e.values):
                if k is None:
                    src = self.ev(v, ctx)
                    o.recok = False
                    for d in src:
                        if d[0] == 'dict':
                            so = self.heap[d[1]]
                            self.join_into(o.keys, so.keys)
                            self.join_into(o.vals, so.vals)
                        else:
                            self.join_into(o.keys, {ANY})
                            self.join_into(o.vals, {ANY})
                    continue
                kv = self.ev(k, ctx)
                vv = self.ev(v, ctx)
                self.join_into(o.keys, kv)
                self.join_into(o.vals, vv)
                c = const_str(k)
                if c is not None:
                    self.join_into(o.rec.setdefault(c, set()), vv)
                else:
                    o.recok = False
            return {('dict', site)}
        if T in (ast.ListComp, ast.SetComp, ast.GeneratorExp, ast.DictComp):
            s = self.scope_of_node[id(e)]
            cctx = Ctx(s)
            for i, g in enumerate(e.generators):
                it = self.ev(g.iter, ctx if i == 0 else cctx)
                self.assign(g.target, self.iter_elems(it), cctx, None)
                for c in g.ifs:
                    self.ev(c, cctx)
                    p, _ = {}, {}
                    self.narrow_facts(c, p, {})
                    if p:
                        cctx = Ctx(s, {**cctx.narrow, **p})
            site = self.site_of(e)
            if T is ast.DictComp:
                o = self.obj(site, 'dict')
                o.recok = False
                self.join_into(o.keys, self.ev(e.key, cctx))
                self.join_into(o.vals, self.ev(e.value, cctx))
                return {('dict', site)}
            kind = {ast.ListComp: 'list', ast.SetComp: 'set',
                    ast.GeneratorExp: 'iter'}[T]
            o = self.obj(site, kind)
            self.add_elems(o, self.ev(e.elt, cctx))
            return {(kind, site)}
        if T is ast.BoolOp:
            out = set()
            for v in e.values:
                out |= self.ev(v, ctx)
            return out
        if T is ast.UnaryOp:
            v = self.ev(e.operand, ctx)
            if isinstance(e.op, ast.Not):
                return {BOOL}
            out = set()
            for d in v:
                if d in (INT, BOOL):
                    out.add(INT)
                elif d in (FLOAT, COMPLEX) and not isinstance(e.op,
                                                               ast.Invert):
                    out.add(d)
                elif d in SCALARS:
                    pass  # TypeError: no value
                else:
                    out.add(ANY)
            return out
        if T is ast.BinOp:
            return self.binop(e.op, self.ev(e.left, ctx),
                              self.ev(e.right, ctx), e)
        if T is ast.Compare:
            vs = [self.ev(e.left, ctx)] + [self.ev(c, ctx)
                                          for c in e.comparators]
            for op, a, b in zip(e.ops, vs, vs[1:]):
                if not isinstance(op, (ast.Is, ast.IsNot)):
                    if self.user_dunder_operand(a | b):
                        return {ANY}
            return {BOOL}
        if T is ast.IfExp:
            self.ev(e.test, ctx)
            bctx, ectx = self.narrow_expr(e.test, ctx)
            return self.ev(e.body, bctx) | self.ev(e.orelse, ectx)
        if T is ast.NamedExpr:
            v = self.ev(e.value, ctx)
            self.store_name(e.target.id, v, ctx)
            return v
        if T is ast.Lambda:
            s = self.scope_of_node[id(e)]
            for d in e.args.defaults:
                self.ev(d, ctx)
            a = e.args
            pos = a.posonlyargs + a.args
            for p, d in zip(pos[len(pos) - len(a.defaults):], a.defaults):
                self.join_into(self.getvar((s.qual, p.arg)),
                               self.exprs.get(id(d), set()))
            r = self.ev(e.body, Ctx(s))
            self.join_into(self.returns.setdefault(s.qual, set()), r)
            if s.qual in self.fescaped:
                for p in s.params + s.kwonly:
                    self.join_into(self.getvar((s.qual, p)), {ANY})
                self.escape(r)
            return {('func', s.qual)}
        if T is ast.Attribute:
            return self.attr(self.ev(e.value, ctx), e.attr, ctx, e)
        if T is ast.Subscript:
            base = self.ev(e.value, ctx)
            key = self.ev(e.slice, ctx)
            return self.subscript(base, e.slice, key, e)
        if T is ast.Slice:
            for x in (e.lower, e.upper, e.step):
                if x is not None:
                    self.ev(x, ctx)
            return {ANY}
        if T is ast.Call:
            return self.ev_call(e, ctx)
        if T is ast.Starred:
            return self.ev(e.value, ctx)
        if T in (ast.Await, ast.Yield, ast.YieldFrom):
            q = self.func_qual(ctx)
            if T is ast.Yield:
                v = self.ev(e.value, ctx) if e.value is not None else {NONE}
                if q is not None:
                    self.join_into(self.yields.setdefault(q, set()), v)
            elif T is ast.YieldFrom:
                v = self.ev(e.value, ctx)
                if q is not None:
                    self.join_into(self.yields.setdefault(q, set()),
                                   self.iter_elems(v))
            else:
                self.escape(self.ev(e.value, ctx))
            return {ANY}
        # anything else: evaluate the children, the value is anything, and
        # the children's values may be in it
        for c in ast.iter_child_nodes(e):
            if isinstance(c, ast.expr):
                self.escape(self.ev(c, ctx))
        return {ANY}

    def narrow_expr(self, test, ctx):
        pos, neg = {}, {}
        self.narrow_facts(test, pos, neg)
        def mk(facts):
            nw = dict(ctx.narrow)
            for k, f in facts.items():
                if self.narrowable(ctx.scope, k):
                    nw[k] = compose(nw[k], f) if k in nw else f
            return Ctx(ctx.scope, nw)
        return mk(pos), mk(neg)

    def user_dunder_operand(self, v):
        for d in v:
            if d == ANY:
                return False
            if d[0] == 'inst':
                return True
        return False

    def binop(self, op, a, b, node):
        if ANY in a or ANY in b:
            return {ANY}
        out = set()
        for x in a:
            for y in b:
                out |= self.binop1(op, x, y, node)
        return out

    def binop1(self, op, x, y, node):
        r = self.binop2(op, x, y, node)
        # PLR 6.7: an operator on builtin scalars it is not defined for
        # raises TypeError: no value
        if r == {ANY} and x in SCALARS and y in SCALARS:
            return set()
        return r

    def binop2(self, op, x, y, node):
        num = (INT, BOOL)
        if x[0] == 'inst' or y[0] == 'inst':
            return {ANY}
        if isinstance(op, (ast.BitAnd, ast.BitOr, ast.BitXor)):
            if x == BOOL and y == BOOL:
                return {BOOL}
            if x in num and y in num:
                return {INT}
            if x[0] in ('set', 'dict') and y[0] == x[0]:
                site = self.site_of(node, 'op')
                o = self.obj(site, x[0])
                if x[0] == 'set':
                    self.add_elems(o, self.heap[x[1]].elems |
                                   self.heap[y[1]].elems)
                else:
                    o.recok = False
                    for s in (x[1], y[1]):
                        self.join_into(o.keys, self.heap[s].keys)
                        self.join_into(o.vals, self.heap[s].vals)
                return {(x[0], site)}
            return {ANY}
        if isinstance(op, (ast.LShift, ast.RShift)):
            return {INT} if x in num and y in num else {ANY}
        if isinstance(op, ast.Add):
            if x in num and y in num:
                return {INT}
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT}
            if x == STR and y == STR:
                return {STR}
            if x == BYTES and y == BYTES:
                return {BYTES}
            if x[0] in ('list', 'tuple') and y[0] == x[0]:
                site = self.site_of(node, 'add')
                o = self.obj(site, x[0])
                self.add_elems(o, self.iter_elems({x}) | self.iter_elems({y}))
                return {(x[0], site)}
            if COMPLEX in (x, y) and {x, y} <= {INT, BOOL, FLOAT, COMPLEX}:
                return {COMPLEX}
            return {ANY}
        if isinstance(op, ast.Sub):
            if x in num and y in num:
                return {INT}
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT}
            if x[0] == 'set' and y[0] == 'set':
                site = self.site_of(node, 'sub')
                o = self.obj(site, 'set')
                self.add_elems(o, self.heap[x[1]].elems)
                return {('set', site)}
            if {x, y} <= {INT, BOOL, FLOAT, COMPLEX}:
                return {COMPLEX}
            return {ANY}
        if isinstance(op, ast.Mult):
            if x in num and y in num:
                return {INT}
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT}
            if (x == STR and y in num) or (y == STR and x in num):
                return {STR}
            if (x == BYTES and y in num) or (y == BYTES and x in num):
                return {BYTES}
            for s, n in ((x, y), (y, x)):
                if s[0] in ('list', 'tuple') and n in num:
                    site = self.site_of(node, 'mul')
                    o = self.obj(site, s[0])
                    self.add_elems(o, self.iter_elems({s}))
                    return {(s[0], site)}
            if {x, y} <= {INT, BOOL, FLOAT, COMPLEX}:
                return {COMPLEX}
            return {ANY}
        if isinstance(op, ast.Div):
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT}
            if {x, y} <= {INT, BOOL, FLOAT, COMPLEX}:
                return {COMPLEX}
            return {ANY}
        if isinstance(op, ast.FloorDiv):
            if x in num and y in num:
                return {INT}
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT}
            return {ANY}
        if isinstance(op, ast.Mod):
            if x in num and y in num:
                return {INT}
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT}
            if x == STR:
                return {STR}
            if x == BYTES:
                return {BYTES}
            return {ANY}
        if isinstance(op, ast.Pow):
            if x in num and y in num:
                return {INT, FLOAT}
            if {x, y} <= {INT, BOOL, FLOAT}:
                return {FLOAT, COMPLEX}
            if {x, y} <= {INT, BOOL, FLOAT, COMPLEX}:
                return {COMPLEX}
            return {ANY}
        return {ANY}

    # ---------------------------------------------------------------
    # attributes, subscripts, iteration
    def attr(self, base, a, ctx, node):
        out = set()
        for d in base:
            k = d[0]
            if d == ANY:
                out.add(ANY)
            elif k == 'inst':
                out |= self.inst_attr(d[1], a, ctx, node)
            elif k == 'class':
                c = d[1]
                q = self.lookup_method(c, a)
                if q is not None:
                    s = self.scopes[q]
                    if s.mkind == 'class':
                        out.add(('cmeth', q, c))
                    elif s.mkind in ('property', 'setter') or s.opaque:
                        out.add(ANY)
                    else:
                        out.add(('func', q))
                    continue
                v = self.lookup_class_attr(c, a)
                if v is not None:
                    out |= v
                if v is None or self.class_opaque(c):
                    out.add(ANY)
            elif k == 'super':
                c = d[1]
                selfv = self.getvar((d[2], self.scopes[d[2]].params[0])) \
                    if self.scopes[d[2]].params else set()
                found = False
                for sd in selfv:
                    if sd[0] != 'inst':
                        out.add(ANY)
                        continue
                    q = self.lookup_method(sd[1], a, after=c)
                    if q is not None:
                        out.add(('bmeth', q, sd[1]))
                        found = True
                    else:
                        out.add(ANY)
                if not found:
                    out.add(ANY)
            elif k in HEAPKINDS or d in SCALARS:
                kind = k if k in HEAPKINDS else d[0]
                pyt = PYTYPES.get(kind)
                member = getattr(pyt, a, None) if pyt is not None else None
                if member is None:
                    out.add(ANY)
                elif hasattr(member, '__get__') and not callable(member):
                    # a data attribute of the builtin type (int.real)
                    out |= DATA_ATTRS.get((kind, a), {ANY})
                elif callable(member):
                    out.add(('bimeth', kind, a, d))
                else:
                    out.add(ANY)
            else:
                out.add(ANY)
        return out

    def inst_attr(self, c, a, ctx, node):
        out = set()
        if self.class_opaque(c):
            out.add(ANY)
        ci = self.classes.get(c)
        q = self.lookup_method(c, a)
        if q is not None:
            s = self.scopes[q]
            if s.mkind == 'property':
                self.call_func(q, [{('inst', c)}], {}, ctx, node)
                out |= self.returns.get(q, set())
            elif s.mkind == 'static':
                out.add(('func', q))
            elif s.mkind == 'class':
                out.add(('cmeth', q, c))
            else:
                out.add(('bmeth', q, c))
        for cc in self.mro(c):
            cci = self.classes.get(cc)
            if cci is None:
                out.add(ANY)
                break
            if a in cci.fields:
                out |= cci.fields[a]
            if a in cci.attrs:
                out |= cci.attrs[a]
                for v in cci.attrs[a]:
                    if v[0] == 'inst' and self.defines(v[1], '__get__'):
                        out.add(ANY)
        # fields are recorded under the class of self in the method that
        # stores them, which includes every subclass of it
        return out

    def subscript(self, base, key_node, key, node):
        out = set()
        is_slice = isinstance(key_node, ast.Slice)
        for d in base:
            k = d[0]
            if d == ANY:
                out.add(ANY)
            elif d == STR:
                out.add(STR)
            elif d == BYTES:
                out.add(BYTES if is_slice else INT)
            elif d in SCALARS:
                pass  # not subscriptable: TypeError, no value
            elif k == 'list':
                if is_slice:
                    site = self.site_of(node, 'slice')
                    o = self.obj(site, 'list')
                    self.add_elems(o, self.heap[d[1]].elems)
                    out.add(('list', site))
                else:
                    out |= self.heap[d[1]].elems
            elif k == 'tuple':
                o = self.heap[d[1]]
                if is_slice:
                    site = self.site_of(node, 'slice')
                    so = self.obj(site, 'tuple')
                    self.add_elems(so, o.elems)
                    out.add(('tuple', site))
                    continue
                i = const_int(key_node)
                if o.comps is not None and i is not None and \
                        -len(o.comps) <= i < len(o.comps):
                    out |= o.comps[i]
                else:
                    out |= o.elems
            elif k == 'dict':
                o = self.heap[d[1]]
                c = const_str(key_node)
                if o.recok and c is not None and not o.escaped:
                    out |= o.rec.get(c, set())
                else:
                    out |= o.vals
            elif k == 'inst':
                q = None if self.class_opaque(d[1]) else \
                    self.lookup_method(d[1], '__getitem__')
                if q is not None:
                    out |= self.returns.get(q, set())
                    self.escape_func(q)
                else:
                    out.add(ANY)
            else:
                out.add(ANY)
        return out

    def iter_elems(self, v):
        out = set()
        for d in v:
            k = d[0]
            if d == ANY:
                out.add(ANY)
            elif d == STR:
                out.add(STR)
            elif d == BYTES:
                out.add(INT)
            elif d in SCALARS:
                pass  # not iterable: TypeError, no value
            elif k in ('list', 'tuple', 'set', 'iter'):
                out |= self.heap[d[1]].elems
            elif k == 'dict':
                out |= self.heap[d[1]].keys
            elif k == 'gen':
                out |= self.yields.get(d[1], set())
            elif k == 'inst':
                q = None if self.class_opaque(d[1]) else \
                    self.lookup_method(d[1], '__iter__')
                if q is not None:
                    for r in self.returns.get(q, set()):
                        if r[0] == 'gen':
                            out |= self.yields.get(r[1], set())
                        else:
                            out.add(ANY)
                    self.escape_func(q)
                else:
                    out.add(ANY)
            else:
                out.add(ANY)
        return out

    # ---------------------------------------------------------------
    # calls
    def ev_call(self, e, ctx):
        f = self.ev(e.func, ctx)
        args = []
        for a in e.args:
            if isinstance(a, ast.Starred):
                args.append(('*', self.ev(a.value, ctx)))
            else:
                args.append(self.ev(a, ctx))
        kwargs = {}
        for kw in e.keywords:
            v = self.ev(kw.value, ctx)
            kwargs[kw.arg if kw.arg is not None else '**'] = v
        # super() in a method
        if isinstance(e.func, ast.Name) and e.func.id == 'super' and \
                not e.args:
            s = ctx.scope
            while s is not None and s.kind not in ('func',):
                s = s.parent
            if s is not None and s.cls is not None:
                return {('super', s.cls, s.qual)}
            return {ANY}
        out = set()
        for d in f:
            out |= self.call_desc(d, args, kwargs, ctx, e)
        return out

    def call_desc(self, d, args, kwargs, ctx, node):
        k = d[0]
        if k == 'func':
            return self.call_user(d[1], args, kwargs, ctx, node, None)
        if k == 'bmeth':
            return self.call_user(d[1], args, kwargs, ctx, node,
                                  {('inst', d[2])})
        if k == 'cmeth':
            return self.call_user(d[1], args, kwargs, ctx, node,
                                  {('class', d[2])})
        if k == 'class':
            c = d[1]
            inst = {('inst', c)}
            if self.unknown_base(c):
                inst = inst | {ANY}
            if self.class_opaque(c) and not self.classes[c].dataclass:
                self.escape(self.all_args(args, kwargs))
                q = self.lookup_method(c, '__init__')
                if q is not None:
                    self.escape_func(q)
                return inst
            ci = self.classes[c]
            q = self.lookup_method(c, '__init__')
            if q is not None:
                self.call_user(q, args, kwargs, ctx, node, inst)
            elif ci.dataclass:
                self.dataclass_init(c, args, kwargs)
            elif args or kwargs:
                self.escape(self.all_args(args, kwargs))
            return inst
        if k == 'builtin':
            return self.call_builtin(d[1], args, kwargs, ctx, node)
        if k == 'bimeth':
            return self.call_bimeth(d, args, kwargs, ctx, node)
        if k == 'inst':
            q = None if self.class_opaque(d[1]) else \
                self.lookup_method(d[1], '__call__')
            if q is not None:
                return self.call_user(q, args, kwargs, ctx, node, {d})
        self.escape(self.all_args(args, kwargs))
        return {ANY}

    def all_args(self, args, kwargs):
        out = set()
        for a in args:
            out |= a[1] if isinstance(a, tuple) and a and a[0] == '*' \
                else a
        for v in kwargs.values():
            out |= v
        return out

    def dataclass_init(self, c, args, kwargs):
        ci = self.classes[c]
        names = []
        for cc in reversed(self.mro(c)):
            cci = self.classes.get(cc)
            if cci is not None and cci.dataclass:
                for n, _ in cci.dc_fields:
                    if n not in names:
                        names.append(n)
        pos = 0
        for a in args:
            if isinstance(a, tuple) and a and a[0] == '*':
                for n in names[pos:]:
                    self.join_into(ci.fields.setdefault(n, set()),
                                   self.iter_elems(a[1]))
                pos = len(names)
                continue
            if pos < len(names):
                self.join_into(ci.fields.setdefault(names[pos], set()), a)
            pos += 1
        for n, v in kwargs.items():
            if n == '**':
                for m in names:
                    self.join_into(ci.fields.setdefault(m, set()), {ANY})
            else:
                self.join_into(ci.fields.setdefault(n, set()), v)
        for cc in self.mro(c):
            cci = self.classes.get(cc)
            if cci is None:
                continue
            for n, dv in cci.dc_fields:
                if dv is not None:
                    dvs = self.exprs.get(id(dv), {ANY})
                    if isinstance(dv, ast.Call):
                        dvs = {ANY}
                    self.join_into(ci.fields.setdefault(n, set()), dvs)

    def call_user(self, q, args, kwargs, ctx, node, selfv):
        s = self.scopes.get(q)
        if s is None or s.opaque or s.is_async:
            self.escape(self.all_args(args, kwargs) | (selfv or set()))
            if s is not None:
                self.escape_func(q)
            return {ANY}
        params = list(s.params)
        bound = set()
        if selfv is not None and params:
            self.join_into(self.getvar((q, params[0])), selfv)
            bound.add(params[0])
            params = params[1:]
        i = 0
        rest = []
        for a in args:
            if isinstance(a, tuple) and a and a[0] == '*':
                el = self.iter_elems(a[1])
                for p in params[i:]:
                    self.join_into(self.getvar((q, p)), el)
                if s.vararg:
                    rest.append(el)
                i = len(params)
                continue
            if i < len(params):
                self.join_into(self.getvar((q, params[i])), a)
                bound.add(params[i])
            else:
                rest.append(a)
            i += 1
        if rest and s.vararg:
            o = self.obj('va:' + q, 'tuple')
            for r in rest:
                self.add_elems(o, r)
        for n, v in kwargs.items():
            if n == '**':
                for p in params + s.kwonly:
                    self.join_into(self.getvar((q, p)), self.dict_vals(v))
                if s.kwarg:
                    o = self.obj('kw:' + q, 'dict')
                    self.join_into(o.vals, self.dict_vals(v))
                continue
            if n in params or n in s.kwonly:
                self.join_into(self.getvar((q, n)), v)
            elif s.kwarg:
                o = self.obj('kw:' + q, 'dict')
                o.recok = False
                self.join_into(o.vals, v)
        if s.is_gen:
            return {('gen', q)}
        return set(self.returns.get(q, set()))

    def dict_vals(self, v):
        out = set()
        for d in v:
            if d[0] == 'dict':
                out |= self.heap[d[1]].vals
            else:
                out.add(ANY)
        return out

    def call_func(self, q, args, kwargs, ctx, node):
        return self.call_user(q, args[1:], kwargs, ctx, node, args[0])

    def new_seq(self, node, kind, elems, tag=''):
        site = self.site_of(node, kind + tag)
        o = self.obj(site, kind)
        self.add_elems(o, elems)
        return {(kind, site)}

    def call_callable(self, f, args, ctx, node):
        """Call each callable in f with args (for map, sorted's key...)."""
        out = set()
        for d in f:
            out |= self.call_desc(d, args, {}, ctx, node)
        return out

    def call_builtin(self, name, args, kwargs, ctx, node):
        A = [a if not (isinstance(a, tuple) and a and a[0] == '*')
             else self.iter_elems(a[1]) for a in args]
        starred = any(isinstance(a, tuple) and a and a[0] == '*'
                      for a in args)
        a0 = A[0] if A else set()
        if name in NONDET:
            # the verifier's nondeterministic values (the front end's
            # builtins): a value of the type, or None for the assumption
            return set(NONDET[name])
        if name == 'len':
            self.dunder_escape(a0, '__len__')
            return {INT}
        if name in ('int',):
            self.dunder_escape(a0, '__int__')
            return {INT}
        if name == 'float':
            return {FLOAT}
        if name == 'complex':
            return {COMPLEX}
        if name in ('str', 'repr', 'ascii', 'chr', 'hex', 'bin', 'oct',
                    'format', 'input'):
            for m in ('__str__', '__repr__', '__format__'):
                self.dunder_escape(a0, m)
            return {STR}
        if name in ('bool', 'isinstance', 'issubclass', 'callable',
                    'hasattr', 'any', 'all'):
            if name in ('any', 'all'):
                pass
            if name == 'bool':
                self.dunder_escape(a0, '__bool__')
            return {BOOL}
        if name in ('ord', 'hash', 'id'):
            self.dunder_escape(a0, '__hash__')
            return {INT}
        if name == 'abs':
            out = set()
            for d in a0:
                out |= {INT} if d in (INT, BOOL) else (
                    {FLOAT} if d in (FLOAT, COMPLEX) else {ANY})
            return out
        if name == 'round':
            return {INT} if len(A) <= 1 and 'ndigits' not in kwargs else (
                {INT, FLOAT})
        if name == 'divmod':
            site = self.site_of(node, 'divmod')
            o = self.obj(site, 'tuple')
            r = {INT} if a0 <= {INT, BOOL} and (A[1] if len(A) > 1 else set()
                                                ) <= {INT, BOOL} else {
                                                    INT, FLOAT, ANY}
            if o.comps is None:
                o.comps = [set(), set()]
            for c in o.comps:
                self.join_into(c, r)
            self.add_elems(o, r)
            return {('tuple', site)}
        if name == 'print':
            return {NONE}
        if name == 'range':
            return self.new_seq(node, 'iter', {INT}, 'range')
        if name in ('list', 'tuple', 'set', 'frozenset', 'sorted',
                    'reversed'):
            kind = {'list': 'list', 'tuple': 'tuple', 'set': 'set',
                    'frozenset': 'set', 'sorted': 'list',
                    'reversed': 'iter'}[name]
            el = self.iter_elems(a0) if A else set()
            if starred:
                el = {ANY}
            if name == 'sorted' and 'key' in kwargs:
                self.call_callable(kwargs['key'], [el], ctx, node)
            return self.new_seq(node, kind, el)
        if name == 'enumerate':
            site = self.site_of(node, 'enum_t')
            t = self.obj(site, 'tuple')
            el = self.iter_elems(a0)
            if t.comps is None:
                t.comps = [set(), set()]
            self.join_into(t.comps[0], {INT})
            self.join_into(t.comps[1], el)
            self.add_elems(t, el | {INT})
            return self.new_seq(node, 'iter', {('tuple', site)})
        if name == 'zip':
            site = self.site_of(node, 'zip_t')
            t = self.obj(site, 'tuple')
            els = [self.iter_elems(a) for a in A]
            if starred:
                t.comps = None
                self.add_elems(t, {ANY})
            else:
                if t.comps is None:
                    t.comps = [set() for _ in els]
                for c, el in zip(t.comps, els):
                    self.join_into(c, el)
                for el in els:
                    self.add_elems(t, el)
            return self.new_seq(node, 'iter', {('tuple', site)})
        if name in ('min', 'max'):
            el = self.iter_elems(a0) if len(A) == 1 else set().union(*A) \
                if A else set()
            if 'default' in kwargs:
                el = el | kwargs['default']
            if 'key' in kwargs:
                self.call_callable(kwargs['key'], [el], ctx, node)
            return el
        if name == 'sum':
            el = self.iter_elems(a0)
            out = set()
            for d in el | (A[1] if len(A) > 1 else {INT}):
                out |= {INT} if d in (INT, BOOL) else (
                    {FLOAT} if d == FLOAT else {ANY})
            return out
        if name == 'map':
            if len(A) >= 2:
                r = self.call_callable(a0, [self.iter_elems(a)
                                            for a in A[1:]], ctx, node)
                return self.new_seq(node, 'iter', r)
        if name == 'filter':
            if len(A) == 2:
                el = self.iter_elems(A[1])
                if a0 != {NONE}:
                    self.call_callable(a0 - {NONE}, [el], ctx, node)
                return self.new_seq(node, 'iter', el)
        if name == 'iter':
            if len(A) == 1:
                return self.new_seq(node, 'iter', self.iter_elems(a0))
        if name == 'next':
            out = self.iter_elems(a0)
            if len(A) > 1:
                out = out | A[1]
            return out
        if name == 'dict':
            site = self.site_of(node, 'dict')
            o = self.obj(site, 'dict')
            if A:
                o.recok = False
                for d in a0:
                    if d[0] == 'dict':
                        so = self.heap[d[1]]
                        self.join_into(o.keys, so.keys)
                        self.join_into(o.vals, so.vals)
                        if so.recok:
                            for kk, vv in so.rec.items():
                                self.join_into(o.rec.setdefault(kk, set()),
                                               vv)
                    else:
                        for p in self.iter_elems({d}):
                            self.join_into(o.keys, self.item_at({p}, 0, 2,
                                                                False))
                            self.join_into(o.vals, self.item_at({p}, 1, 2,
                                                                False))
            for kk, vv in kwargs.items():
                if kk == '**':
                    o.recok = False
                    self.join_into(o.keys, {STR})
                    self.join_into(o.vals, self.dict_vals(vv))
                else:
                    self.join_into(o.keys, {STR})
                    self.join_into(o.vals, vv)
                    self.join_into(o.rec.setdefault(kk, set()), vv)
            return {('dict', site)}
        if name in ('bytes', 'bytearray'):
            return {BYTES} if name == 'bytes' else {ANY}
        if name in ('type', 'object', 'super', 'getattr', 'vars', 'open',
                    'setattr', 'globals', 'locals', 'eval', 'exec',
                    'staticmethod', 'classmethod', 'property', 'memoryview',
                    'slice', 'compile', 'dir', '__import__', 'breakpoint',
                    'delattr', 'help', 'aiter', 'anext', 'pow'):
            if name == 'pow':
                if all(x <= {INT, BOOL} for x in A[:2]) and len(A) == 3:
                    return {INT}
                return self.binop(ast.Pow(), a0, A[1] if len(A) > 1 else
                                  set(), node)
            self.escape(self.all_args(args, kwargs))
            return {ANY}
        # an exception class or another builtin: called, it is anything
        self.escape(self.all_args(args, kwargs))
        return {ANY}

    def dunder_escape(self, v, m):
        for d in v:
            if d[0] == 'inst' and not self.class_opaque(d[1]):
                q = self.lookup_method(d[1], m)
                if q is not None:
                    self.escape_func(q)

    def call_bimeth(self, d, args, kwargs, ctx, node):
        kind, m, base = d[1], d[2], d[3]
        A = [a if not (isinstance(a, tuple) and a and a[0] == '*')
             else self.iter_elems(a[1]) for a in args]
        a0 = A[0] if A else set()
        if kind == 'str':
            if m in STR_TO_STR:
                return {STR}
            if m in STR_TO_INT:
                return {INT}
            if m in STR_TO_BOOL:
                return {BOOL}
            if m in STR_TO_LIST:
                return self.new_seq(node, 'list', {STR})
            if m in ('partition', 'rpartition'):
                site = self.site_of(node, 'part')
                o = self.obj(site, 'tuple')
                if o.comps is None:
                    o.comps = [set(), set(), set()]
                for c in o.comps:
                    self.join_into(c, {STR})
                self.add_elems(o, {STR})
                return {('tuple', site)}
            if m == 'encode':
                return {BYTES}
            return {ANY}
        if kind == 'bytes':
            if m == 'decode' or m == 'hex':
                return {STR}
            if m in ('find', 'count', 'index', 'rfind'):
                return {INT}
            return {ANY}
        if kind in ('int', 'bool'):
            if m in ('bit_length', 'bit_count', 'conjugate'):
                return {INT}
            if m == 'to_bytes':
                return {BYTES}
            return {ANY}
        if kind == 'float':
            if m == 'is_integer':
                return {BOOL}
            return {ANY}
        if kind in ('list',):
            o = self.heap[base[1]]
            if m == 'append':
                self.add_elems(o, a0)
                return {NONE}
            if m == 'insert':
                self.add_elems(o, A[1] if len(A) > 1 else set())
                return {NONE}
            if m == 'extend':
                self.add_elems(o, self.iter_elems(a0))
                return {NONE}
            if m == 'pop':
                return set(o.elems)
            if m in ('index', 'count'):
                return {INT}
            if m in ('remove', 'clear', 'reverse'):
                return {NONE}
            if m == 'sort':
                if 'key' in kwargs:
                    self.call_callable(kwargs['key'], [set(o.elems)], ctx,
                                       node)
                return {NONE}
            if m == 'copy':
                return self.new_seq(node, 'list', set(o.elems))
            self.escape({base})
            return {ANY}
        if kind == 'tuple':
            if m in ('index', 'count'):
                return {INT}
            return {ANY}
        if kind == 'set':
            o = self.heap[base[1]]
            if m == 'add':
                self.add_elems(o, a0)
                return {NONE}
            if m == 'update':
                for a in A:
                    self.add_elems(o, self.iter_elems(a))
                return {NONE}
            if m in ('remove', 'discard', 'clear'):
                return {NONE}
            if m == 'pop':
                return set(o.elems)
            if m in ('issubset', 'issuperset', 'isdisjoint'):
                return {BOOL}
            if m in ('union', 'intersection', 'difference',
                     'symmetric_difference', 'copy'):
                el = set(o.elems)
                if m in ('union', 'symmetric_difference'):
                    for a in A:
                        el |= self.iter_elems(a)
                return self.new_seq(node, 'set', el)
            self.escape({base})
            return {ANY}
        if kind == 'dict':
            o = self.heap[base[1]]
            c = const_str(node.args[0]) if node.args else None
            if m == 'get':
                if o.recok and c is not None and not o.escaped:
                    r = set(o.rec.get(c, set()))
                else:
                    r = set(o.vals)
                return r | (A[1] if len(A) > 1 else {NONE})
            if m == 'setdefault':
                v = A[1] if len(A) > 1 else {NONE}
                self.join_into(o.keys, a0)
                self.join_into(o.vals, v)
                if c is not None and o.recok:
                    self.join_into(o.rec.setdefault(c, set()), v)
                elif o.recok:
                    o.recok = False
                    self.changed = True
                if o.recok and c is not None:
                    return set(o.rec.get(c, set()))
                return set(o.vals)
            if m == 'pop':
                r = set(o.rec.get(c, set())) if (o.recok and c is not None
                                                 ) else set(o.vals)
                return r | (A[1] if len(A) > 1 else set())
            if m == 'popitem':
                site = self.site_of(node, 'item')
                t = self.obj(site, 'tuple')
                if t.comps is None:
                    t.comps = [set(), set()]
                self.join_into(t.comps[0], o.keys)
                self.join_into(t.comps[1], o.vals)
                self.add_elems(t, o.keys | o.vals)
                return {('tuple', site)}
            if m == 'keys':
                return self.new_seq(node, 'iter', set(o.keys), 'keys')
            if m == 'values':
                return self.new_seq(node, 'iter', set(o.vals), 'values')
            if m == 'items':
                site = self.site_of(node, 'item')
                t = self.obj(site, 'tuple')
                if t.comps is None:
                    t.comps = [set(), set()]
                self.join_into(t.comps[0], o.keys)
                self.join_into(t.comps[1], o.vals)
                self.add_elems(t, o.keys | o.vals)
                return self.new_seq(node, 'iter', {('tuple', site)})
            if m == 'update':
                if o.recok:
                    o.recok = False
                    self.changed = True
                for a in A:
                    for dd in a:
                        if dd[0] == 'dict':
                            so = self.heap[dd[1]]
                            self.join_into(o.keys, so.keys)
                            self.join_into(o.vals, so.vals)
                        else:
                            self.join_into(o.keys, {ANY})
                            self.join_into(o.vals, {ANY})
                for kk, vv in kwargs.items():
                    self.join_into(o.keys, {STR})
                    self.join_into(o.vals, vv if kk != '**' else {ANY})
                return {NONE}
            if m == 'copy':
                site = self.site_of(node, 'copy')
                n = self.obj(site, 'dict')
                self.join_into(n.keys, o.keys)
                self.join_into(n.vals, o.vals)
                if o.recok:
                    for kk, vv in o.rec.items():
                        self.join_into(n.rec.setdefault(kk, set()), vv)
                else:
                    n.recok = False
                return {('dict', site)}
            if m == 'clear':
                return {NONE}
            self.escape({base})
            return {ANY}
        if kind == 'iter':
            self.escape({base})
            return {ANY}
        return {ANY}


PYTYPES = {'int': int, 'bool': bool, 'float': float, 'str': str,
           'bytes': bytes, 'complex': complex, 'None': type(None),
           'list': list, 'tuple': tuple, 'dict': dict, 'set': set}
DATA_ATTRS = {('int', 'real'): {INT}, ('int', 'imag'): {INT},
              ('int', 'numerator'): {INT}, ('int', 'denominator'): {INT},
              ('bool', 'real'): {INT}, ('bool', 'imag'): {INT},
              ('bool', 'numerator'): {INT}, ('bool', 'denominator'): {INT},
              ('float', 'real'): {FLOAT}, ('float', 'imag'): {FLOAT},
              ('complex', 'real'): {FLOAT}, ('complex', 'imag'): {FLOAT}}


NONDET = {'nondet_int': {INT}, 'nondet_float': {FLOAT},
          'nondet_bool': {BOOL}, 'nondet_str': {STR},
          'nondet_string': {STR}, 'nondet_bytes': {BYTES},
          'nondet_complex': {COMPLEX}, 'nondet_list': {ANY},
          'nondet_dict': {ANY}, '__CPROVER_assume': {NONE},
          '__VERIFIER_assume': {NONE}}


class Ctx:
    __slots__ = ('scope', 'narrow')

    def __init__(self, scope, narrow=None):
        self.scope = scope
        self.narrow = narrow or {}


def compose(f, g):
    return ('and', f, g)


BUILTIN_CLASS_DESC = {'int': INT, 'float': FLOAT, 'bool': BOOL, 'str': STR,
                      'bytes': BYTES, 'complex': COMPLEX,
                      'list': 'list', 'tuple': 'tuple', 'dict': 'dict',
                      'set': 'set', 'frozenset': 'set'}


def atom_for_class(c, an):
    d = BUILTIN_CLASS_DESC.get(c)
    if isinstance(d, tuple):
        out = d
        return out
    return None


def type_names(node):
    if isinstance(node, ast.Name):
        return (node.id,)
    if isinstance(node, ast.Tuple):
        out = []
        for e in node.elts:
            if not isinstance(e, ast.Name):
                return None
            out.append(e.id)
        return tuple(out)
    return None


def matches_class(d, classes, an):
    """Whether isinstance(value of d, classes) is True, False or unknown
    (None)."""
    res = False
    for c in classes:
        if c in an.classes:
            if d[0] == 'inst':
                if c in an.mro(d[1]):
                    return True
                if an.class_opaque(d[1]):
                    res = None
            continue
        if c not in BUILTIN_CLASS_DESC and c != 'object':
            return None
        if c == 'object':
            return True
        if d[0] == 'inst':
            if an.class_opaque(d[1]):
                res = None
            continue
        bd = BUILTIN_CLASS_DESC[c]
        if c == 'int' and d in (INT, BOOL):
            return True
        if isinstance(bd, tuple):
            if d == bd:
                return True
        else:
            if d[0] == bd:
                if bd == 'set' and c == 'frozenset':
                    return None
                if bd == 'set' and c == 'set':
                    return None  # frozenset values share the kind
                return True
        if d[0] in ('iter', 'func', 'bmeth', 'cmeth', 'gen', 'class',
                    'module', 'builtin', 'bimeth', 'super'):
            res = None if res is not True else res
    return res


def const_str(node):
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value
    return None


def const_int(node):
    if isinstance(node, ast.Constant) and isinstance(node.value, int) and \
            not isinstance(node.value, bool):
        return node.value
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub) and \
            isinstance(node.operand, ast.Constant) and \
            isinstance(node.operand.value, int):
        return -node.operand.value
    return None


def may_fall_through(stmts):
    for st in stmts:
        if isinstance(st, (ast.Return, ast.Raise)):
            return False
        if isinstance(st, ast.If):
            if not may_fall_through(st.body) and \
                    not may_fall_through(st.orelse) and st.orelse:
                return False
        if isinstance(st, ast.While) and isinstance(st.test, ast.Constant) \
                and st.test.value is True and not any(
                    isinstance(n, ast.Break) for n in ast.walk(st)):
            return False
    return True


def analyze_source(src, name='<prog>'):
    tree = ast.parse(src)
    an = Analysis(tree, name)
    an.iterations = an.run()
    return an


def atom_kind(d):
    """The name of a type atom's kind in the annotations."""
    if d in SCALARS:
        return d[0]
    if d[0] in HEAPKINDS or d[0] in ('gen', 'inst', 'class', 'module'):
        return d[0]
    return 'callable'


def annotations(an):
    """The type annotation of every analysed load and call whose set
    holds no "any": [lineno, col, end_lineno, end_col, node type, kinds].
    A set with "any" is left out (nothing is known of it)."""
    out = []
    for nid, v in an.exprs.items():
        n = an.nodes[nid]
        if not isinstance(n, (ast.Name, ast.Attribute, ast.Subscript,
                              ast.Call)):
            continue
        if not v or ANY in v:
            continue
        out.append([n.lineno, n.col_offset, n.end_lineno, n.end_col_offset,
                    type(n).__name__, sorted({atom_kind(d) for d in v})])
    return out


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--annotate':
        # tyan.py --annotate OUT.json SRC...: annotations of each source
        import json
        import os
        files = {}
        for path in sys.argv[3:]:
            an = analyze_source(open(path).read(), path)
            files[os.path.abspath(path)] = annotations(an)
        with open(sys.argv[2], 'w') as f:
            json.dump({'version': 1, 'files': files}, f)
        sys.exit(0)
    if len(sys.argv) > 1 and sys.argv[1] == '--annotate-program':
        # tyan.py --annotate-program OUT.json MAIN MODULE...: the modules
        # MAIN star-imports, analysed as one source (modules first, the
        # `from MODULE import *` lines of MAIN left out: a sound
        # over-approximation of the copied bindings), annotations mapped
        # back to each file
        import json
        import os
        main_path, mods = sys.argv[3], sys.argv[4:]
        names = {os.path.splitext(os.path.basename(m))[0] for m in mods}
        parts, segs, line = [], [], 1
        for path in mods + [main_path]:
            lines = open(path).read().split('\n')
            if path == main_path:
                lines = ['' if any(l.strip() == 'from %s import *' % n
                                   for n in names) else l for l in lines]
            segs.append((line, line + len(lines), os.path.abspath(path)))
            parts.extend(lines)
            line += len(lines)
        an = analyze_source('\n'.join(parts))
        files = {}
        for a in annotations(an):
            for start, end, path in segs:
                if start <= a[0] < end:
                    files.setdefault(path, []).append(
                        [a[0] - start + 1, a[1], a[2] - start + 1] + a[3:])
        with open(sys.argv[2], 'w') as f:
            json.dump({'version': 1, 'files': files}, f)
        sys.exit(0)
    src = open(sys.argv[1]).read()
    an = analyze_source(src)
    print('iterations', an.iterations)
