"""Mechanism screen for T + BSKMHWJ. No performance or search metadata."""
from functools import lru_cache
from math import sqrt

from assess import assess, _mechanism, _blocks, _REFERENCE


def _extend(rows, overlay):
    return tuple(x | y for x,y in zip(rows, overlay))


def _description(t,b,s,k,m,w):
    original = _mechanism(b,s,k,m,w)
    if t == 0:
        return original
    # When there is neither a predictive learner nor an overlay the original
    # comparator used placeholders for pure local replacement. A ghost is
    # indexed and supplies evidence, so these four placeholders no longer apply.
    if not (s or m):
        original = (original[0],) + (frozenset(),)*4 + (original[5],)
    if t == 3:
        # Hit inheritance can affect local ordering only with frequency,
        # or affect the learned component when it switches after reuse.
        state = {'fill-age'} | ({'inherited-reuse'} if b == 2 or w == 2 else set())
        extra = (frozenset(state), frozenset(('victim','return')),
                 frozenset(('return','expiry')), frozenset(('history','promotion')),
                 frozenset(('ghost-tag',)), frozenset(('rank','insertion','reset-age')))
    else:
        chain = t == 2
        extra = (frozenset(),
                 frozenset(('pair','victim','entrant','unused','return')) |
                 ({'descendant'} if chain else set()),
                 frozenset(('return','expiry','reuse-cancels')) |
                 ({'continue-on-unused-replacement'} if chain else set()),
                 frozenset(('one-use-priority',)),
                 frozenset(('ghost-tag','resident-way')),
                 frozenset(('rank','override')))
    return _extend(original,extra)


# These are simplified conceptual relatives, not attributed exact replicas.
# Include more than one ordinary local ordering, as in the frozen library.
_ADDITIONAL = tuple(
    item
    for order in ('recency','fill-age','fill-age frequency')
    for item in (
        ('Ghost-return insertion priority',_blocks(
            order,'victim return','return expiry','promotion',
            'ghost-tag','rank insertion')),
        ('Nonresident history and promotion',_blocks(
            order,'victim return','return expiry','history promotion',
            'ghost-tag','rank insertion')),
        ('Victim and unused successor monitor',_blocks(
            order,'pair victim entrant unused return','return reuse-cancels',
            'admission-credit','ghost-tag resident-way','admission')),
    )
)

@lru_cache(None)
def _closest(t,b,s,k,m,w,expanded):
    x = _description(t,b,s,k,m,w)
    def cosine(y):
        return sum(len(a & z)/sqrt(len(a)*len(z)) for a,z in zip(x,y))/6
    library = _REFERENCE + _ADDITIONAL if expanded else _REFERENCE
    return max(((cosine(y),name) for name,y in library),key=lambda v:v[0])


def _review(pid,expanded):
    if not isinstance(pid,str) or len(pid)!=8 or pid[0] not in '0123':
        raise ValueError('Supply an eight-digit TBSKMHWJ string')
    prior = assess(pid[1:])
    t,b,s,k,m,h,w,j = map(int,pid)
    if t == 3 and b == 0:
        raise ValueError('Restoring fill age requires an age-based local ranking')
    if not t and not expanded:
        return prior
    similarity, nearest = _closest(t,b,s,k,m,2 if w==2 else 0,expanded)
    if not t:
        return dict(prior, similarity=similarity, nearest=nearest)
    if t == 1:
        grade,family = 1,'One-time successor preference'
        reason = ('A victim return can direct the next eviction toward the unused entrant. '
                  'This changes the action of a familiar displacement monitor.')
    elif t == 2:
        grade,family = 2,'Preference follows unused successors'
        reason = ('A return can nominate a different occupant after several intervening '
                  'displacements, but only through an uninterrupted chain of unused successors. '
                  'A comparison with the immediate successor rule is needed.')
    else:
        grade,family = 1,'Return-conditioned state restoration'
        reason = ('Age reset and inherited reuse class adapt history-based promotion. '
                  'An inherited class is distinct from a newly observed hit.')
    # One scalar grade reflects the strongest component. Do not add points for
    # a stack of independently supplied ideas. Keep both labels when necessary.
    if prior['grade'] >= grade:
        family = prior['family']+' + '+family
        reason += ' '+prior['reason']
    return dict(similarity=similarity, nearest=nearest, grade=max(grade,prior['grade']),
                family=family, reason=reason)


def assess_extra(pid):
    """Frozen-reference score. A leading 0 preserves the entire original result."""
    return _review(pid,False)


def assess_extra_expanded(pid):
    """Sensitivity score with additional ghost comparators for every policy."""
    return _review(pid,True)
