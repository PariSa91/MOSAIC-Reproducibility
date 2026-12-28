"""Fixed mechanism screen for BSKMHWJ. Only the seven mechanism fields are inputs."""
from math import sqrt
from functools import lru_cache

# Each row is an equal-energy block. Tokens represent functional relations,
# not syntax, empirical frequencies, data-derived weights, or reviewer scores.
def _blocks(*rows):
    blocks = tuple(frozenset(r.split()) for r in rows)
    assert len(blocks) == 6 and all(blocks)
    return blocks

def _mechanism(b,s,k,m,w):
    state = ('recency', 'fill-age', 'fill-age frequency')[b]
    if not s and not m:
        return _blocks(state,'resident-order','touch','local-state','index-free','rank')
    key = ('pc','region','pc region','pc predecessor','pc pressure')[k]
    # Local state, evidence source, observation rule, target, generalisation,
    # and how a learned value changes a decision.
    evidence = ('','resident hit unused','resident first-hit unused')[s]
    observed = ('','hit eviction','bounded-first-hit eviction')[s]
    target = 'reuse-counter' if s else ''
    index = 'signature '+key
    action = 'rank live score'
    if m:
        if m == 1: observed += ' next-fill exclusive'
        else: observed += ' first-return dual-tags expiry'
        evidence += ' pair '+(
            '', 'victim entrant', 'victim entrant', 'victim runner-up',
            'victim base-alternative disagreement', 'expert-alternatives disagreement'
        )[m]
        if m == 5:
            target += ' selector-credit'
            index += ' joint-key'
            action = 'rank live switch selector'
        else:
            target += ' signed-pair'
            if s: action += ' reuse-switch' if w == 2 else ' blend'
    return _blocks(state,evidence,observed,target,index,action)

def _templates():
    # Include earlier available design families, not only public named mechanisms.
    for b in range(3):
        yield ('recency','fill-age','frequency-adjusted age')[b],_mechanism(b,0,0,0,0)
        for k in range(5):
            for s in (0,1,2):
                if s:
                    yield ('','signature reuse','bounded reuse')[s],_mechanism(b,s,k,0,0)
                for w in ((0,2) if s else (0,)):
                    # The previous grammar can give each learner the same key.
                    yield 'earlier MOSAIC paired feedback',_mechanism(b,s,k,1,w)
    # Conceptual comparators only. They represent a subset of each system's
    # features. Descriptions and differences are in assess.md.
    for k in ('pc','region'):
        yield 'SHiP-like signature insertion',_blocks(
            'fill-age','resident hit unused','hit eviction','reuse-counter',
            'signature '+k,'rank insertion')
        yield 'last-victim signature feedback',_blocks(
            'fill-age','victim','next-fill','return-counter',
            'signature '+k,'rank live score')
    yield 'virtual bypass monitor',_blocks(
        'fill-age','pair victim entrant','first-return','admission-credit',
        'global','admission')
    yield 'delayed pairwise ranking',_blocks(
        'recency','pair victim runner-up','first-return dual-tags',
        'signed-pair','object-features','rank live score')
    yield 'regret for an eviction expert',_blocks(
        'recency frequency','victim expert-alternatives','return expiry',
        'selector-credit','global','rank live switch selector')
    yield 'leader-set dueling',_blocks(
        'fill-age','expert-alternatives sampled-sets','miss',
        'selector-credit','global','rank switch selector')

_REFERENCE = tuple(_templates())

@lru_cache(None)
def _nearest(b,s,k,m,w):
    x = _mechanism(b,s,k,m,w)
    def cosine(y):
        # Dot product of two unit-length vectors formed by concatenating
        # independently L2-normalised binary blocks and dividing by sqrt(6).
        return sum(len(a & z)/sqrt(len(a)*len(z)) for a,z in zip(x,y))/6
    score, label = max(((cosine(y),name) for name,y in _REFERENCE),key=lambda v:v[0])
    return score,label

def assess(pid):
    """Assess a canonical seven-character candidate. Leading zeroes are significant."""
    if not isinstance(pid,str) or len(pid)!=7 or any(not '0'<=x<='9' for x in pid):
        raise ValueError('Supply a seven-digit BSKMHWJ string')
    b,s,k,m,h,w,j = map(int,pid)
    if (b>2 or s>2 or k>4 or m>5 or h>3 or w>2 or j>2
        or (not b and j!=1) or (m<2 and h) or (not s and m in (4,5))
        or (not m and not s and k) or (w and (not s or m in (0,5)))):
        raise ValueError('Noncanonical BSKMHWJ: '+pid)
    similarity, nearest = _nearest(b,s,k,m,int(w==2)*2)
    # Grade is a separate categorical judgment, not a cosine threshold.
    if m == 5:
        grade, family = 2, 'Pair-conditioned choice of selector'
        reason = ('A later reference to either rival trains a switch for this pair of signatures. '
                  'Expert regret and delayed preference learning both have precedents.')
    elif m == 4:
        grade, family = 2, 'Disagreement with the base victim'
        reason = ('Only a departure from the base decision creates a contest. Its outcome changes '
                  'both signature scores and can affect which departures are tested next.')
    elif m == 3:
        grade, family = 1, 'Competition between eviction candidates'
        reason = ('Training from the first reference to one of two competing victims adapts '
                  'delayed pairwise ranking to two signature counters.')
    elif m == 2:
        grade, family = 1, 'First return of entrant or victim'
        reason = ('Keeping both identities after eviction changes the observation window. '
                  'The underlying competition and opposing updates have close precedents.')
    elif m == 1:
        grade, family = 0, 'Earlier paired feedback'
        reason = ('The earlier MOSAIC already compared entrant and victim at the next fill '
                  'and trained both signatures. Adjusting the blend adds no mechanism.')
    elif s:
        grade, family = 0, ('','Signature reuse','Bounded signature reuse')[s]
        reason = 'The previous policy language already learns this reuse target.'
    else:
        grade, family = 0, ('Recency','Fill age','Age and frequency')[b]
        reason = 'The policy ranks by a familiar resident ordering without learned feedback.'
    return dict(similarity=similarity, nearest=nearest, grade=grade, family=family, reason=reason)
