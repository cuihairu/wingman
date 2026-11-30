/**
 * transform.ts branch coverage: applyTransform pass-through, getByPath boundaries,
 * predicate operators (eq/ne/gt/lt/match), directive operators (mul/div/add/sub/iso*),
 * aggregate empty-array/NaN filtering, and the three resolveValue forms.
 */
import { applyTransform, getByPath } from '@/plugin/transform';

describe('applyTransform pass-through branches', () => {
  const root = { a: 1 };

  it('returns the input unchanged when there is no transform', () => {
    expect(applyTransform(root, undefined)).toBe(root);
  });

  it('returns the input unchanged when expr is blank and there is no template', () => {
    expect(applyTransform(root, { expr: '   ' })).toBe(root);
  });

  it('returns a primitive (numeric) template directly', () => {
    expect(applyTransform(root, { template: 42 })).toBe(42);
  });

  it('maps a template array item by item', () => {
    expect(applyTransform({ x: 5 }, { template: ['$.x', 'lit'] })).toEqual([5, 'lit']);
  });

  it('reads a $$.-prefixed template string from root and passes plain strings through', () => {
    expect(applyTransform(root, { template: '$$.a' })).toBe(1);
    expect(applyTransform(root, { template: '$.a' })).toBe(1);
    expect(applyTransform(root, { template: 'plain' })).toBe('plain');
  });
});

describe('getByPath boundaries', () => {
  it('returns undefined for an empty expression; $ and $. return the root', () => {
    expect(getByPath({ a: 1 }, '')).toBeUndefined();
    expect(getByPath({ a: 1 }, '$')).toEqual({ a: 1 });
    expect(getByPath({ a: 1 }, '$.')).toEqual({ a: 1 });
  });

  it('adds the $. prefix automatically when missing', () => {
    expect(getByPath({ a: { b: 2 } }, 'a.b')).toBe(2);
  });

  it('returns undefined for out-of-range or non-array indices', () => {
    expect(getByPath({ arr: [1, 2] }, '$.arr[1]')).toBe(2);
    expect(getByPath({ arr: [1] }, '$.arr[5]')).toBeUndefined();
    expect(getByPath({ notArr: 3 }, '$.notArr[0]')).toBeUndefined();
  });

  it('returns undefined when an intermediate node is null', () => {
    expect(getByPath({ a: null }, '$.a.b')).toBeUndefined();
  });

  it('takes the raw lookup branch for non-identifier keys', () => {
    expect(getByPath({ a: 7 }, '$.a-b')).toBeUndefined();
    expect(getByPath({ arr: [{ v: 9 }] }, '$.arr[0].v')).toBe(9);
  });
});

describe('predicate operators', () => {
  const root = {};
  const data = {
    items: [
      { n: 1, s: 'alpha' },
      { n: 2, s: 'beta' },
    ],
  };
  const forEach = (where: any) =>
    applyTransform(data, {
      template: { forEach: { path: '$.items', where, template: { n: '$.n' } } },
    });

  it('eq / ne', () => {
    expect(forEach({ eq: ['$.n', 1] })).toEqual([{ n: 1 }]);
    expect(forEach({ ne: ['$.n', 1] })).toEqual([{ n: 2 }]);
  });

  it('gt / lt', () => {
    expect(forEach({ gt: ['$.n', 1] })).toEqual([{ n: 2 }]);
    expect(forEach({ lt: ['$.n', 2] })).toEqual([{ n: 1 }]);
  });

  it('contains / match (string regex and RegExp instance)', () => {
    expect(forEach({ contains: ['$.s', 'alp'] })).toEqual([{ n: 1 }]);
    expect(forEach({ match: ['$.s', '^be'] })).toEqual([{ n: 2 }]);
    expect(forEach({ match: ['$.s', new RegExp('^al')] })).toEqual([{ n: 1 }]);
  });

  it('compares against undefined when the where argument is a non-array scalar; $$. reads from root', () => {
    // A non-array argument takes only args[0] and compares it to args[1]=undefined
    expect(forEach({ eq: 1 })).toEqual([]);
    const withRoot = { threshold: 1, items: [{ n: 1 }, { n: 2 }] };
    expect(
      applyTransform(withRoot, {
        template: {
          forEach: {
            path: '$.items',
            where: { gt: ['$.n', '$$.threshold'] },
            template: { n: '$.n' },
          },
        },
      }),
    ).toEqual([{ n: 2 }]);
  });

  it('match falls back to an empty string for null values', () => {
    const d = { items: [{ s: null }] };
    expect(
      applyTransform(d, {
        template: { forEach: { path: '$.items', where: { match: ['$.s', ''] }, template: 1 } },
      }),
    ).toEqual([1]);
  });

  it('contains falls back to an empty string for null values', () => {
    const d = { items: [{ s: null }, { s: 'ab' }] };
    expect(
      applyTransform(d, {
        template: { forEach: { path: '$.items', where: { contains: ['$.s', ''] }, template: 1 } },
      }),
    ).toEqual([1, 1]);
  });

  it('contains falls back to an empty string for missing (undefined) fields', () => {
    const d = { items: [{}, { s: 'ab' }] };
    expect(
      applyTransform(d, {
        template: {
          forEach: { path: '$.items', where: { contains: ['$.s', 'ab'] }, template: 1 },
        },
      }),
    ).toEqual([1]);
  });

  it('contains matches everything with an empty string when the second argument is missing', () => {
    const d = { items: [{ s: 'anything' }, { s: 'other' }] };
    expect(
      applyTransform(d, {
        template: { forEach: { path: '$.items', where: { contains: ['$.s'] }, template: 1 } },
      }),
    ).toEqual([1, 1]);
  });

  it('match matches everything with an empty regex when the second argument is missing', () => {
    const d = { items: [{ s: 'anything' }, { s: 'other' }] };
    expect(
      applyTransform(d, {
        template: { forEach: { path: '$.items', where: { match: ['$.s'] }, template: 1 } },
      }),
    ).toEqual([1, 1]);
  });

  it('does not filter when where is missing, empty, or uses an unknown operator', () => {
    expect(forEach(undefined)).toEqual([{ n: 1 }, { n: 2 }]);
    expect(forEach({})).toEqual([{ n: 1 }, { n: 2 }]);
    expect(forEach({ bogus: ['$.n', 1] })).toEqual([{ n: 1 }, { n: 2 }]);
  });
});

describe('remaining directive operators', () => {
  const o = { v: 6, sec: 3, ms: 1000 };

  it('mul / div (including division by zero and invalid multiplier fallbacks)', () => {
    expect(applyTransform(o, { template: { mul: { value: '$.v', by: 10 } } })).toBe(60);
    expect(applyTransform(o, { template: { mul: { value: '$.v', by: 'x' } } })).toBeUndefined();
    expect(applyTransform(o, { template: { div: { value: '$.v', by: 4 } } })).toBe(1.5);
    expect(applyTransform(o, { template: { div: { value: '$.v', by: 0 } } })).toBeUndefined();
  });

  it('add / sub (missing operands treated as 0)', () => {
    expect(applyTransform(o, { template: { add: { a: '$.v', b: 1 } } })).toBe(7);
    expect(applyTransform(o, { template: { add: {} } })).toBe(0);
    expect(applyTransform(o, { template: { sub: { a: '$.v', b: 1 } } })).toBe(5);
    expect(applyTransform(o, { template: { sub: {} } })).toBe(0);
  });

  it('number / msFromSec return undefined for invalid input', () => {
    expect(applyTransform(o, { template: { number: '$.v' } })).toBe(6);
    expect(applyTransform(o, { template: { number: 'nope' } })).toBeUndefined();
    expect(applyTransform(o, { template: { msFromSec: '$.sec' } })).toBe(3000);
    expect(applyTransform(o, { template: { msFromSec: 'nope' } })).toBeUndefined();
  });

  it('toFixed returns undefined without a value and treats invalid digits as 0', () => {
    expect(applyTransform(o, { template: { toFixed: { value: 'nope' } } })).toBeUndefined();
    expect(applyTransform(o, { template: { toFixed: { value: '$.v', digits: 'x' } } })).toBe(6);
  });

  it('isoFromMs / isoFromSec return undefined for invalid input', () => {
    expect(applyTransform(o, { template: { isoFromMs: 'nope' } })).toBeUndefined();
    expect(applyTransform(o, { template: { isoFromSec: 'nope' } })).toBeUndefined();
    expect(typeof applyTransform(o, { template: { isoFromMs: '$.ms' } })).toBe('string');
  });

  it('returns a plain (non-directive) pluck value unchanged', () => {
    const out = applyTransform(
      { arr: [{ v: 1 }] },
      { template: { pluck: { path: '$.arr', value: { nested: true } } } },
    );
    expect(out).toEqual([{ nested: true }]);
  });

  it('reads a $$.-prefixed pluck value from root', () => {
    const out = applyTransform(
      { tag: 'T', arr: [{ v: 1 }] },
      { template: { pluck: { path: '$.arr', value: '$$.tag' } } },
    );
    expect(out).toEqual(['T']);
  });

  it('treats an unknown single-key directive as a plain object', () => {
    expect(applyTransform(o, { template: { bogus: 1 } })).toEqual({ bogus: 1 });
  });

  it('treats a multi-key object as a plain template, not a directive', () => {
    expect(applyTransform(o, { template: { k: '$.v', j: '$.sec' } })).toEqual({ k: 6, j: 3 });
  });
});

describe('pluck value directives and aggregate boundaries', () => {
  it('supports a directive as the pluck value', () => {
    const out = applyTransform(
      { arr: [{ v: '1' }, { v: '2' }] },
      { template: { pluck: { path: '$.arr', value: { number: '$.v' } } } },
    );
    expect(out).toEqual([1, 2]);
  });

  it('sum/avg filter NaN and avg returns 0 for an empty array', () => {
    const base = { arr: [{ v: '1' }, { v: 'x' }] };
    expect(applyTransform(base, { template: { sum: { path: '$.arr', value: '$.v' } } })).toBe(1);
    expect(
      applyTransform({ arr: [] }, { template: { avg: { path: '$.arr', value: '$.v' } } }),
    ).toBe(0);
    expect(
      applyTransform({ arr: [{ v: 'x' }] }, { template: { avg: { path: '$.arr', value: '$.v' } } }),
    ).toBe(0);
  });

  it('returns empty results when the path is missing (undefined falls back to || [])', () => {
    expect(
      applyTransform({ n: 1 }, { template: { forEach: { path: '$.missing', template: '$' } } }),
    ).toEqual([]);
    expect(
      applyTransform({ n: 1 }, { template: { map: { path: '$.missing', template: '$' } } }),
    ).toEqual([]);
    expect(
      applyTransform({ n: 1 }, { template: { pluck: { path: '$.missing', value: '$' } } }),
    ).toEqual([]);
    expect(applyTransform({ n: 1 }, { template: { sum: { path: '$.missing', value: '$' } } })).toBe(
      0,
    );
  });

  it('returns 0 for aggregates and [] for forEach/map/pluck when the path is not an array', () => {
    expect(applyTransform({ n: 1 }, { template: { sum: { path: '$.n', value: '$' } } })).toBe(0);
    expect(
      applyTransform({ n: 1 }, { template: { forEach: { path: '$.n', template: '$' } } }),
    ).toEqual([]);
    expect(applyTransform({ n: 1 }, { template: { map: { path: '$.n', template: '$' } } })).toEqual(
      [],
    );
    expect(applyTransform({ n: 1 }, { template: { pluck: { path: '$.n', value: '$' } } })).toEqual(
      [],
    );
  });
});
