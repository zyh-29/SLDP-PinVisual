import { cellPattern, describeCell, dotPositions, toBraille } from '../braille';

const dots = (text: string) => toBraille(text).cells.map((c) => c.dots.join(''));
const names = (text: string) => toBraille(text).cells.map((c) => c.name);

describe('text to braille (UEB, uncontracted)', () => {
  it('spells letters', () => {
    expect(dots('abc')).toEqual(['1', '12', '14']);
    expect(dots('w')).toEqual(['2456']);
    expect(dots('z')).toEqual(['1356']);
  });

  it('marks a capital letter, and a word in capitals once', () => {
    expect(names('Hi')).toEqual(['capital sign', 'h', 'i']);
    expect(dots('OK go')).toEqual(['6', '6', '135', '13', '', '1245', '135']);
    expect(names('A')).toEqual(['capital sign', 'a']);
  });

  it('writes numbers with a number sign, and marks a letter a to j straight after one', () => {
    expect(names('42')).toEqual(['number sign', '4', '2']);
    expect(dots('42')).toEqual(['3456', '145', '12']);
    expect(names('3.5')).toEqual(['number sign', '3', 'decimal point', '5']);
    expect(names('2b')).toEqual(['number sign', '2', 'letter sign', 'b']);
    expect(names('2x')).toEqual(['number sign', '2', 'x']);
    expect(names('1 a')).toEqual(['number sign', '1', 'space', 'a']);
  });

  it('punctuation and spaces', () => {
    expect(names('Hi, you!')).toEqual(['capital sign', 'h', 'i', 'comma', 'space', 'y', 'o', 'u', 'exclamation mark']);
    expect(names('"no"')).toEqual(['opening quote', 'n', 'o', 'closing quote']);
    expect(names('  a   b  ')).toEqual(['a', 'space', 'b']);
  });

  it('knows which word each cell spells', () => {
    const b = toBraille('Hi  there 42');
    expect(b.words).toEqual(['Hi', 'there', '42']);
    expect(b.cells.map((c) => c.word ?? '_').join('')).toBe('000_11111_222');
  });

  it('leaves out what it has no braille for, and says so', () => {
    expect(toBraille('a€b')).toMatchObject({ skipped: ['€'] });
    expect(names('a€b')).toEqual(['a', 'b']);
  });
});

describe('a braille cell on the pins', () => {
  it('on 2 × 3: sideways, dots 1 2 3 along the bottom row and 4 5 6 along the top', () => {
    const p = cellPattern({ dots: [1, 2, 5], name: 'h' }, 2, 3);
    expect(p.cells.join('')).toBe(['010', '110'].join(''));
    expect(cellPattern({ dots: [1, 2, 3, 4, 5, 6], name: 'all' }, 2, 3).cells.join('')).toBe('111111');
  });

  it('on 2 × 3: turning the board a quarter turn clockwise gives the upright cell, not its mirror image', () => {
    const at = dotPositions(2, 3)!;
    // Clockwise, (row, col) goes to (col, 1 - row).
    const turned = ([1, 2, 3, 4, 5, 6] as const).map((d) => [at[d].col, 1 - at[d].row]);
    expect(turned).toEqual([[0, 0], [1, 0], [2, 0], [0, 1], [1, 1], [2, 1]]);
  });

  it('on 3 × 2 (the preview of a turned 2 × 3 board): upright, filling it', () => {
    expect(cellPattern({ dots: [1, 2, 5], name: 'h' }, 3, 2).cells.join('')).toBe(['10', '11', '00'].join(''));
  });

  it('on a bigger grid: in the middle', () => {
    expect(dotPositions(5, 6)).toMatchObject({ 1: { row: 1, col: 2 }, 6: { row: 3, col: 3 } });
  });

  it('not at all on a grid smaller than a cell', () => {
    expect(dotPositions(2, 2)).toBeNull();
    expect(cellPattern({ dots: [1], name: 'a' }, 2, 2).cells.every((v) => v === 0)).toBe(true);
  });

  it('is described for a screen reader', () => {
    expect(describeCell({ dots: [1, 2, 5], name: 'h' })).toBe('h, dots 1 2 5');
    expect(describeCell({ dots: [1], name: 'a' })).toBe('a, dot 1');
    expect(describeCell({ dots: [], name: 'space' })).toBe('space, no dots');
  });
});
