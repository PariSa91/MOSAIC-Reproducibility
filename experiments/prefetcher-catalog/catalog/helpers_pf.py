import re
def esc(s):
    s=str(s)
    s=s.replace('\\','/').replace('{','(').replace('}',')')
    for a,b in [('&','\\&'),('%','\\%'),('#','\\#'),('_','\\_'),('$','\\$'),('^','\\^{}'),('~','\\~{}')]: s=s.replace(a,b)
    s=s.replace('<->','$\\leftrightarrow$').replace('<-','$\\gets$').replace('->','$\\to$').replace('--','{-}{-}').replace('!=','$\\neq$')
    s=s.replace('<=','$\\leq$').replace('>=','$\\geq$').replace('<','$<$').replace('>','$>$').replace('|','$|$')
    s=s.replace('\u2013','--').replace('\u2014','--').replace('\u00d7','$\\times$')
    return s.encode('ascii','ignore').decode()
def sgn(x,n=1): return ('$+$' if x>=0 else '$-$')+f'{abs(x):.{n}f}'
KW=r'\b(if|then|else|for|do|return|and|or|not|in|while)\b'
def pline(l):
    ind=(len(l)-len(l.lstrip(' ')))//2; t=l.strip(); com=''
    if ' // ' in t: t,com=t.split(' // ',1)
    t=t.replace('\\','/').replace('{','(').replace('}',')')
    out=[]
    # tokenise operators before escaping
    rep=[('<-','\x01'),('!=','\x02'),('<=','\x03'),('>=','\x04'),('==','\x05'),('++','\x06'),('--','\x07'),('>>','\x08'),('<<','\x0e'),(' * ','\x0f')]
    for a,b in rep: t=t.replace(a,b)
    for a,b in [('&','\\&'),('%','\\%'),('#','\\#'),('_','\\_'),('$','\\$'),('^','\\^{}'),('~','\\~{}'),('<','$<$'),('>','$>$'),('|','$|$')]: t=t.replace(a,b)
    for a,b in [('\x01','$\\gets$'),('\x02','$\\neq$'),('\x03','$\\leq$'),('\x04','$\\geq$'),('\x05','$=$'),('\x06','{\\small$+\\!+$}'),('\x07','{\\small$-\\!-$}'),('\x08','$\\gg$'),('\x0e','$\\ll$'),('\x0f','\\,$\\cdot$\\,')]: t=t.replace(a,b)
    t=re.sub(KW,r'\\textbf{\1}',t)
    t=t.encode('ascii','ignore').decode()
    t=re.sub(r'(?<=[A-Za-z0-9\)])\+(?=[A-Za-z0-9\(])',r'+\\allowbreak ',t)
    c=('\\quad{\\color{black!60}$\\triangleright$\\,'+esc(com)+'}') if com else ''
    return ind,t+c
def wrapb(items,bold_event=True):
    o=[]
    for it in items:
        it=str(it)
        if bold_event and ':' in it:
            a,b=it.split(':',1); o.append('\\textbf{'+esc(a.strip())+':} '+esc(b.strip()))
        else: o.append(esc(it))
    return '\\\\ '.join(o)
