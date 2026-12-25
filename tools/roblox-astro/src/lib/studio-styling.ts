/**
 * Modern Roblox Studio UI Styling & UIFlexItem layout engine.
 * Property names, enum values, and defaults match Full-API-Dump.json.
 */

export type UIFlexMode = 'None' | 'Grow' | 'Shrink' | 'Fill' | 'Custom';
export type ItemLineAlignment = 'Automatic' | 'Start' | 'Center' | 'End' | 'Stretch';
export type UIFlexAlignment = 'None' | 'Fill' | 'SpaceAround' | 'SpaceBetween' | 'SpaceEvenly';
export type FillDirection = 'Horizontal' | 'Vertical';
export type PreferredInput = 'KeyboardAndMouse' | 'Gamepad' | 'Touch' | 'MicroGamepad';
export type PreferredTextSize = 'Medium' | 'Large' | 'Larger' | 'Largest';
export type DisplaySize = 'Small' | 'Medium' | 'Large';

export interface Color3Value {
  r: number;
  g: number;
  b: number;
}

export interface UDimValue {
  scale: number;
  offset: number;
}

export interface UDim2Value {
  x: UDimValue;
  y: UDimValue;
}

export interface Vector2Value {
  x: number;
  y: number;
}

export interface NumberRangeValue {
  min: number;
  max: number;
}

export type StylePropertyValue =
  | string
  | number
  | boolean
  | null
  | Color3Value
  | UDimValue
  | UDim2Value
  | Vector2Value
  | NumberRangeValue
  | Record<string, unknown>;

export interface StyleRuleNode {
  id: string;
  name: string;
  className: 'StyleRule';
  index: number;
  priority: number;
  selector: string;
  selectorError: string;
  properties: Record<string, StylePropertyValue>;
  propertyTransitions?: Record<string, unknown>;
}

export interface StyleDeriveNode {
  id: string;
  name: string;
  className: 'StyleDerive';
  index: number;
  priority: number;
  styleSheetId: string | null;
  styleSheet?: StyleSheetNode;
}

export interface StyleLinkNode {
  id: string;
  name: string;
  className: 'StyleLink';
  styleSheetId: string | null;
  styleSheet?: StyleSheetNode;
}

export interface StyleQueryNode {
  id: string;
  name: string;
  className: 'StyleQuery';
  aspectRatioRange: NumberRangeValue;
  isActive: boolean;
  maxSize: Vector2Value;
  minSize: Vector2Value;
  preferredInput: PreferredInput;
  preferredTextSize: PreferredTextSize;
  reducedMotionEnabled: boolean;
  viewportDisplaySize: DisplaySize;
  rules?: StyleRuleNode[];
}

export interface StyleSheetNode {
  id: string;
  name: string;
  className: 'StyleSheet';
  rules: StyleRuleNode[];
  derives: StyleDeriveNode[];
  queries?: StyleQueryNode[];
  tokens?: Record<string, StylePropertyValue>;
}

export interface UIFlexItemSpec {
  flexMode: UIFlexMode;
  growRatio: number;
  itemLineAlignment: ItemLineAlignment;
  shrinkRatio: number;
}

export interface GuiStyleNode {
  id?: string;
  name: string;
  className: string;
  tags?: string[];
  attributes?: Record<string, unknown>;
  parent?: GuiStyleNode | null;
  styleLink?: StyleLinkNode | null;
  pseudoInstances?: Record<string, Record<string, StylePropertyValue>>;
  properties?: Record<string, StylePropertyValue>;
}

export interface StyleQueryContext {
  viewportSize?: Vector2Value;
  preferredInput?: PreferredInput;
  preferredTextSize?: PreferredTextSize;
  reducedMotionEnabled?: boolean;
  viewportDisplaySize?: DisplaySize;
}

export type SelectorCombinator = 'descendant' | 'child';

export interface CompoundSelector {
  universal: boolean;
  className: string | null;
  id: string | null;
  tags: string[];
  pseudoInstance: string | null;
  pseudoStates: string[];
}

export interface SelectorSegment {
  combinator: SelectorCombinator | null;
  compound: CompoundSelector;
}

export interface SelectorSpecificity {
  ids: number;
  classesAndStates: number;
  typesAndPseudos: number;
  score: number;
}

export interface ParsedComplexSelector {
  raw: string;
  segments: SelectorSegment[];
  specificity: SelectorSpecificity;
}

export interface ParseSelectorResult {
  selectors: ParsedComplexSelector[];
  error: string;
}

export interface ResolvedGuiStyle {
  properties: Record<string, StylePropertyValue>;
  pseudoInstances: Record<string, Record<string, StylePropertyValue>>;
  matchedRules: Array<{
    rule: StyleRuleNode;
    sheetId: string;
    sheetName: string;
    specificity: SelectorSpecificity;
    pseudoInstance: string | null;
  }>;
  visitedSheets: string[];
  cyclesDetected: string[];
}

export interface ResolveStyleOptions {
  sheetMap?: Map<string, StyleSheetNode> | Record<string, StyleSheetNode>;
  queryContext?: StyleQueryContext;
  pseudoInstance?: string | null;
  includeNodeProperties?: boolean;
}

export interface FlexPadding {
  top: number;
  right: number;
  bottom: number;
  left: number;
}

export interface FlexItemInput {
  id?: string;
  baseSize: { width: number; height: number };
  flex?: Partial<UIFlexItemSpec>;
  minSize?: { width?: number; height?: number };
  maxSize?: { width?: number; height?: number };
}

export interface FlexLayoutItemResult {
  id?: string;
  index: number;
  x: number;
  y: number;
  width: number;
  height: number;
  mainSize: number;
  crossSize: number;
  flexMode: UIFlexMode;
  growRatio: number;
  shrinkRatio: number;
  itemLineAlignment: ItemLineAlignment;
}

export interface FlexLayoutResult {
  items: FlexLayoutItemResult[];
  usedMain: number;
  usedCross: number;
  freeSpace: number;
  contentSize: { width: number; height: number };
}

export interface FlexLayoutOptions {
  fillDirection?: FillDirection;
  defaultItemLineAlignment?: ItemLineAlignment;
}

export function createStyleRule(
  init: Partial<StyleRuleNode> & { id: string; selector?: string },
): StyleRuleNode {
  const selector = init.selector ?? '';
  const parsed = selector ? parseSelector(selector) : { selectors: [], error: '' };
  return {
    id: init.id,
    name: init.name ?? 'StyleRule',
    className: 'StyleRule',
    index: init.index ?? -1,
    priority: init.priority ?? 0,
    selector,
    selectorError: init.selectorError ?? parsed.error,
    properties: init.properties ? { ...init.properties } : {},
    ...(init.propertyTransitions ? { propertyTransitions: { ...init.propertyTransitions } } : {}),
  };
}

export function createStyleSheet(
  init: Partial<StyleSheetNode> & { id: string },
): StyleSheetNode {
  return {
    id: init.id,
    name: init.name ?? 'StyleSheet',
    className: 'StyleSheet',
    rules: init.rules ? [...init.rules] : [],
    derives: init.derives ? [...init.derives] : [],
    ...(init.queries ? { queries: [...init.queries] } : {}),
    ...(init.tokens ? { tokens: { ...init.tokens } } : {}),
  };
}

export function createStyleDerive(
  init: Partial<StyleDeriveNode> & { id: string },
): StyleDeriveNode {
  return {
    id: init.id,
    name: init.name ?? 'StyleDerive',
    className: 'StyleDerive',
    index: init.index ?? -1,
    priority: init.priority ?? 0,
    styleSheetId: init.styleSheetId ?? init.styleSheet?.id ?? null,
    ...(init.styleSheet ? { styleSheet: init.styleSheet } : {}),
  };
}

export function createStyleLink(
  init: Partial<StyleLinkNode> & { id: string },
): StyleLinkNode {
  return {
    id: init.id,
    name: init.name ?? 'StyleLink',
    className: 'StyleLink',
    styleSheetId: init.styleSheetId ?? init.styleSheet?.id ?? null,
    ...(init.styleSheet ? { styleSheet: init.styleSheet } : {}),
  };
}

export function createStyleQuery(
  init: Partial<StyleQueryNode> & { id: string },
): StyleQueryNode {
  return {
    id: init.id,
    name: init.name ?? 'StyleQuery',
    className: 'StyleQuery',
    aspectRatioRange: init.aspectRatioRange ?? { min: 0, max: Number.POSITIVE_INFINITY },
    isActive: init.isActive ?? false,
    maxSize: init.maxSize ?? { x: Number.POSITIVE_INFINITY, y: Number.POSITIVE_INFINITY },
    minSize: init.minSize ?? { x: 0, y: 0 },
    preferredInput: init.preferredInput ?? 'KeyboardAndMouse',
    preferredTextSize: init.preferredTextSize ?? 'Medium',
    reducedMotionEnabled: init.reducedMotionEnabled ?? false,
    viewportDisplaySize: init.viewportDisplaySize ?? 'Small',
    ...(init.rules ? { rules: [...init.rules] } : {}),
  };
}

export function createUIFlexItem(init?: Partial<UIFlexItemSpec>): UIFlexItemSpec {
  return {
    flexMode: init?.flexMode ?? 'None',
    growRatio: init?.growRatio ?? 0,
    itemLineAlignment: init?.itemLineAlignment ?? 'Automatic',
    shrinkRatio: init?.shrinkRatio ?? 0,
  };
}

const IDENT_CHAR_RE = /[A-Za-z0-9_-]/;

function isIdentChar(ch: string | undefined): boolean {
  return ch !== undefined && IDENT_CHAR_RE.test(ch);
}

function readIdent(input: string, start: number): { value: string; next: number } {
  let i = start;
  while (i < input.length && isIdentChar(input[i])) {
    i += 1;
  }
  return { value: input.slice(start, i), next: i };
}

function parseCompound(token: string): { compound: CompoundSelector; error: string } {
  const compound: CompoundSelector = {
    universal: false,
    className: null,
    id: null,
    tags: [],
    pseudoInstance: null,
    pseudoStates: [],
  };

  let i = 0;
  while (i < token.length) {
    const ch = token[i];
    if (ch === '*') {
      if (compound.className !== null || compound.universal) {
        return { compound, error: `Unexpected '*' in selector "${token}"` };
      }
      compound.universal = true;
      i += 1;
      continue;
    }

    if (ch === '.') {
      const ident = readIdent(token, i + 1);
      if (!ident.value) {
        return { compound, error: `Empty tag selector in "${token}"` };
      }
      compound.tags.push(ident.value);
      i = ident.next;
      continue;
    }

    if (ch === '#') {
      const ident = readIdent(token, i + 1);
      if (!ident.value) {
        return { compound, error: `Empty name selector in "${token}"` };
      }
      compound.id = ident.value;
      i = ident.next;
      continue;
    }

    if (ch === ':') {
      if (token[i + 1] === ':') {
        const ident = readIdent(token, i + 2);
        if (!ident.value) {
          return { compound, error: `Empty pseudo-instance selector in "${token}"` };
        }
        compound.pseudoInstance = ident.value;
        i = ident.next;
        continue;
      }
      const ident = readIdent(token, i + 1);
      if (!ident.value) {
        return { compound, error: `Empty pseudo-state selector in "${token}"` };
      }
      compound.pseudoStates.push(ident.value);
      i = ident.next;
      continue;
    }

    if (isIdentChar(ch)) {
      const ident = readIdent(token, i);
      if (compound.className !== null || compound.universal) {
        return { compound, error: `Unexpected class selector "${ident.value}" in "${token}"` };
      }
      compound.className = ident.value;
      i = ident.next;
      continue;
    }

    return { compound, error: `Unexpected character "${ch}" in selector "${token}"` };
  }

  return { compound, error: '' };
}

export function computeSelectorSpecificity(segments: SelectorSegment[]): SelectorSpecificity {
  let ids = 0;
  let classesAndStates = 0;
  let typesAndPseudos = 0;

  for (const seg of segments) {
    const c = seg.compound;
    if (c.id !== null) ids += 1;
    classesAndStates += c.tags.length + c.pseudoStates.length;
    if (c.className !== null) typesAndPseudos += 1;
    if (c.pseudoInstance !== null) typesAndPseudos += 1;
  }

  const score = ids * 10000 + classesAndStates * 100 + typesAndPseudos;
  return { ids, classesAndStates, typesAndPseudos, score };
}

export function compareSpecificity(a: SelectorSpecificity, b: SelectorSpecificity): number {
  if (a.ids !== b.ids) return a.ids - b.ids;
  if (a.classesAndStates !== b.classesAndStates) return a.classesAndStates - b.classesAndStates;
  return a.typesAndPseudos - b.typesAndPseudos;
}

function splitSelectorList(raw: string): string[] {
  return raw
    .split(',')
    .map((part) => part.trim())
    .filter((part) => part.length > 0);
}

function parseComplexSelector(raw: string): { parsed: ParsedComplexSelector | null; error: string } {
  const trimmed = raw.trim();
  if (!trimmed) {
    return { parsed: null, error: 'Empty selector' };
  }

  const tokens: Array<{ kind: 'compound' | 'child'; value: string }> = [];
  let i = 0;
  while (i < trimmed.length) {
    while (i < trimmed.length && /\s/.test(trimmed[i])) i += 1;
    if (i >= trimmed.length) break;

    if (trimmed[i] === '>') {
      tokens.push({ kind: 'child', value: '>' });
      i += 1;
      continue;
    }

    const start = i;
    while (i < trimmed.length && !/\s/.test(trimmed[i]) && trimmed[i] !== '>') {
      i += 1;
    }
    tokens.push({ kind: 'compound', value: trimmed.slice(start, i) });
  }

  if (tokens.length === 0) {
    return { parsed: null, error: 'Empty selector' };
  }

  const segments: SelectorSegment[] = [];
  let pendingCombinator: SelectorCombinator | null = null;

  for (const tok of tokens) {
    if (tok.kind === 'child') {
      if (segments.length === 0 || pendingCombinator === 'child') {
        return { parsed: null, error: `Invalid '>' combinator in "${trimmed}"` };
      }
      pendingCombinator = 'child';
      continue;
    }

    const { compound, error } = parseCompound(tok.value);
    if (error) {
      return { parsed: null, error };
    }
    const combinator: SelectorCombinator | null =
      segments.length === 0 ? null : (pendingCombinator ?? 'descendant');
    segments.push({ combinator, compound });
    pendingCombinator = null;
  }

  if (pendingCombinator === 'child') {
    return { parsed: null, error: `Dangling '>' combinator in "${trimmed}"` };
  }

  return {
    parsed: {
      raw: trimmed,
      segments,
      specificity: computeSelectorSpecificity(segments),
    },
    error: '',
  };
}

export function parseSelector(selector: string): ParseSelectorResult {
  const trimmed = selector.trim();
  if (!trimmed) {
    return { selectors: [], error: 'Selector cannot be empty' };
  }
  const parts = splitSelectorList(trimmed);
  if (parts.length === 0) {
    return { selectors: [], error: 'Selector cannot be empty' };
  }

  const selectors: ParsedComplexSelector[] = [];
  for (const part of parts) {
    const { parsed, error } = parseComplexSelector(part);
    if (error || !parsed) {
      return { selectors: [], error: error || `Invalid selector "${part}"` };
    }
    selectors.push(parsed);
  }
  return { selectors, error: '' };
}

function normalizeStateSet(activeStates?: Iterable<string>): Set<string> {
  const set = new Set<string>();
  if (!activeStates) return set;
  for (const state of activeStates) {
    set.add(state.replace(/^:+/, '').toLowerCase());
  }
  return set;
}

function matchCompound(
  compound: CompoundSelector,
  node: GuiStyleNode,
  stateSet: Set<string>,
  checkStates: boolean,
): boolean {
  if (compound.className !== null && node.className !== compound.className) {
    return false;
  }
  if (compound.id !== null && node.name !== compound.id) {
    return false;
  }
  if (compound.tags.length > 0) {
    const nodeTags = node.tags ?? [];
    for (const tag of compound.tags) {
      if (!nodeTags.includes(tag)) return false;
    }
  }
  if (checkStates && compound.pseudoStates.length > 0) {
    for (const state of compound.pseudoStates) {
      if (!stateSet.has(state.toLowerCase())) return false;
    }
  }
  return true;
}

function matchComplexFromRight(
  segments: SelectorSegment[],
  segIndex: number,
  node: GuiStyleNode,
  stateSet: Set<string>,
  isTarget: boolean,
): boolean {
  const seg = segments[segIndex];
  if (!matchCompound(seg.compound, node, stateSet, isTarget)) {
    return false;
  }
  if (segIndex === 0) {
    return true;
  }
  const combinator = seg.combinator;
  if (combinator === 'child') {
    const parent = node.parent ?? null;
    if (!parent) return false;
    return matchComplexFromRight(segments, segIndex - 1, parent, stateSet, false);
  }
  // Descendant combinator: walk ancestors until one matches.
  let ancestor = node.parent ?? null;
  while (ancestor) {
    if (matchComplexFromRight(segments, segIndex - 1, ancestor, stateSet, false)) {
      return true;
    }
    ancestor = ancestor.parent ?? null;
  }
  return false;
}

export interface SelectorMatchResult {
  matched: boolean;
  specificity: SelectorSpecificity | null;
  pseudoInstance: string | null;
  selector: ParsedComplexSelector | null;
}

export function matchSelector(
  selectorOrParsed: string | ParsedComplexSelector | ParseSelectorResult,
  node: GuiStyleNode,
  activeStates?: Iterable<string>,
): SelectorMatchResult {
  const stateSet = normalizeStateSet(activeStates);
  let candidates: ParsedComplexSelector[];

  if (typeof selectorOrParsed === 'string') {
    const parsed = parseSelector(selectorOrParsed);
    if (parsed.error) {
      return { matched: false, specificity: null, pseudoInstance: null, selector: null };
    }
    candidates = parsed.selectors;
  } else if ('segments' in selectorOrParsed) {
    candidates = [selectorOrParsed];
  } else {
    candidates = selectorOrParsed.selectors;
  }

  let best: SelectorMatchResult = {
    matched: false,
    specificity: null,
    pseudoInstance: null,
    selector: null,
  };

  for (const candidate of candidates) {
    const lastIdx = candidate.segments.length - 1;
    if (matchComplexFromRight(candidate.segments, lastIdx, node, stateSet, true)) {
      if (!best.matched || (best.specificity && compareSpecificity(candidate.specificity, best.specificity) > 0)) {
        best = {
          matched: true,
          specificity: candidate.specificity,
          pseudoInstance: candidate.segments[lastIdx].compound.pseudoInstance,
          selector: candidate,
        };
      }
    }
  }

  return best;
}

export function evaluateStyleQuery(query: StyleQueryNode, context: StyleQueryContext = {}): boolean {
  if (context.viewportSize) {
    const { x, y } = context.viewportSize;
    if (x < query.minSize.x || y < query.minSize.y) return false;
    if (x > query.maxSize.x || y > query.maxSize.y) return false;
    const ratio = y > 0 ? x / y : Number.POSITIVE_INFINITY;
    if (ratio < query.aspectRatioRange.min || ratio > query.aspectRatioRange.max) return false;
  }
  if (
    context.preferredInput !== undefined &&
    query.preferredInput !== context.preferredInput
  ) {
    return false;
  }
  if (
    context.preferredTextSize !== undefined &&
    query.preferredTextSize !== context.preferredTextSize
  ) {
    return false;
  }
  if (
    context.reducedMotionEnabled !== undefined &&
    query.reducedMotionEnabled !== context.reducedMotionEnabled
  ) {
    return false;
  }
  if (
    context.viewportDisplaySize !== undefined &&
    query.viewportDisplaySize !== context.viewportDisplaySize
  ) {
    return false;
  }
  return true;
}

function lookupSheet(
  id: string | null,
  inlineSheet: StyleSheetNode | undefined,
  sheetMap: Map<string, StyleSheetNode>,
): StyleSheetNode | null {
  if (inlineSheet) return inlineSheet;
  if (id && sheetMap.has(id)) return sheetMap.get(id) ?? null;
  return null;
}

function toSheetMap(
  sheets: StyleSheetNode[],
  extra?: Map<string, StyleSheetNode> | Record<string, StyleSheetNode>,
): Map<string, StyleSheetNode> {
  const map = new Map<string, StyleSheetNode>();
  for (const sheet of sheets) {
    map.set(sheet.id, sheet);
  }
  if (extra instanceof Map) {
    for (const [k, v] of extra.entries()) map.set(k, v);
  } else if (extra) {
    for (const [k, v] of Object.entries(extra)) map.set(k, v);
  }
  return map;
}

export interface CollectedSheetsResult {
  orderedSheets: StyleSheetNode[];
  cyclesDetected: string[];
}

/**
 * Walks StyleDerive chains in base-first order so overriding sheets appear last.
 * Guards against circular StyleDerive graphs using an active recursion stack.
 */
export function collectDerivedSheets(
  roots: StyleSheetNode[],
  sheetMapInput?: Map<string, StyleSheetNode> | Record<string, StyleSheetNode>,
): CollectedSheetsResult {
  const sheetMap = toSheetMap(roots, sheetMapInput);
  const visited = new Set<string>();
  const visiting = new Set<string>();
  const orderedSheets: StyleSheetNode[] = [];
  const cyclesDetected: string[] = [];

  function visit(sheet: StyleSheetNode): void {
    if (visited.has(sheet.id)) return;
    if (visiting.has(sheet.id)) {
      cyclesDetected.push(sheet.id);
      return;
    }

    visiting.add(sheet.id);
    const derives = [...sheet.derives].sort((a, b) => {
      if (a.priority !== b.priority) return a.priority - b.priority;
      return a.index - b.index;
    });

    for (const derive of derives) {
      const target = lookupSheet(derive.styleSheetId, derive.styleSheet, sheetMap);
      if (!target) continue;
      if (visiting.has(target.id)) {
        cyclesDetected.push(`${sheet.id}->${target.id}`);
        continue;
      }
      visit(target);
    }

    visiting.delete(sheet.id);
    visited.add(sheet.id);
    orderedSheets.push(sheet);
  }

  for (const root of roots) {
    visit(root);
  }

  return { orderedSheets, cyclesDetected };
}

function collectLinkedSheets(
  node: GuiStyleNode,
  sheetMap: Map<string, StyleSheetNode>,
): StyleSheetNode[] {
  const chain: GuiStyleNode[] = [];
  let cursor: GuiStyleNode | null | undefined = node;
  while (cursor) {
    chain.push(cursor);
    cursor = cursor.parent;
  }
  chain.reverse();

  const linked: StyleSheetNode[] = [];
  for (const item of chain) {
    const link = item.styleLink;
    if (!link) continue;
    const sheet = lookupSheet(link.styleSheetId, link.styleSheet, sheetMap);
    if (sheet) linked.push(sheet);
  }
  return linked;
}

function resolveTokenValue(
  value: StylePropertyValue,
  tokens: Record<string, StylePropertyValue>,
): StylePropertyValue {
  if (typeof value === 'string' && value.startsWith('$')) {
    const key = value.slice(1);
    if (Object.prototype.hasOwnProperty.call(tokens, key)) {
      return tokens[key];
    }
  }
  return value;
}

export function resolveGuiComputedStyle(
  node: GuiStyleNode,
  sheets: StyleSheetNode[],
  activeStates?: Iterable<string>,
  options: ResolveStyleOptions = {},
): ResolvedGuiStyle {
  const sheetMap = toSheetMap(sheets, options.sheetMap);
  const linkedSheets = collectLinkedSheets(node, sheetMap);
  const rootSheets = [...linkedSheets, ...sheets];
  const { orderedSheets, cyclesDetected } = collectDerivedSheets(rootSheets, sheetMap);

  const tokens: Record<string, StylePropertyValue> = {};
  for (const sheet of orderedSheets) {
    if (sheet.tokens) {
      Object.assign(tokens, sheet.tokens);
    }
  }

  interface CandidateRule {
    rule: StyleRuleNode;
    sheetId: string;
    sheetName: string;
    sheetOrder: number;
    ruleOrder: number;
    specificity: SelectorSpecificity;
    pseudoInstance: string | null;
  }

  const candidates: CandidateRule[] = [];
  let ruleOrder = 0;

  orderedSheets.forEach((sheet, sheetOrder) => {
    const activeRules: StyleRuleNode[] = [...sheet.rules];
    if (sheet.queries) {
      for (const query of sheet.queries) {
        const active = options.queryContext
          ? evaluateStyleQuery(query, options.queryContext)
          : query.isActive;
        if (active && query.rules) {
          activeRules.push(...query.rules);
        }
      }
    }

    for (const rule of activeRules) {
      const match = matchSelector(rule.selector, node, activeStates);
      if (!match.matched || !match.specificity) continue;
      if (
        options.pseudoInstance !== undefined &&
        options.pseudoInstance !== null &&
        match.pseudoInstance !== options.pseudoInstance
      ) {
        continue;
      }
      candidates.push({
        rule,
        sheetId: sheet.id,
        sheetName: sheet.name,
        sheetOrder,
        ruleOrder: ruleOrder++,
        specificity: match.specificity,
        pseudoInstance: match.pseudoInstance,
      });
    }
  });

  candidates.sort((a, b) => {
    if (a.rule.priority !== b.rule.priority) return a.rule.priority - b.rule.priority;
    if (a.sheetOrder !== b.sheetOrder) return a.sheetOrder - b.sheetOrder;
    const specDiff = compareSpecificity(a.specificity, b.specificity);
    if (specDiff !== 0) return specDiff;
    if (a.rule.index !== b.rule.index) return a.rule.index - b.rule.index;
    return a.ruleOrder - b.ruleOrder;
  });

  const properties: Record<string, StylePropertyValue> = {};
  const pseudoInstances: Record<string, Record<string, StylePropertyValue>> = {};

  for (const entry of candidates) {
    const targetMap = entry.pseudoInstance
      ? (pseudoInstances[entry.pseudoInstance] ??= {})
      : properties;
    for (const [key, rawVal] of Object.entries(entry.rule.properties)) {
      targetMap[key] = resolveTokenValue(rawVal, tokens);
    }
  }

  if (options.includeNodeProperties && node.properties) {
    Object.assign(properties, node.properties);
  }

  return {
    properties,
    pseudoInstances,
    matchedRules: candidates.map((c) => ({
      rule: c.rule,
      sheetId: c.sheetId,
      sheetName: c.sheetName,
      specificity: c.specificity,
      pseudoInstance: c.pseudoInstance,
    })),
    visitedSheets: orderedSheets.map((s) => s.id),
    cyclesDetected,
  };
}

function normalizePadding(padding?: number | Partial<FlexPadding>): FlexPadding {
  if (typeof padding === 'number') {
    return { top: padding, right: padding, bottom: padding, left: padding };
  }
  return {
    top: padding?.top ?? 0,
    right: padding?.right ?? 0,
    bottom: padding?.bottom ?? 0,
    left: padding?.left ?? 0,
  };
}

function effectiveFlexRatios(flex: UIFlexItemSpec): { grow: number; shrink: number } {
  switch (flex.flexMode) {
    case 'Grow':
      return { grow: 1, shrink: 0 };
    case 'Shrink':
      return { grow: 0, shrink: 1 };
    case 'Fill':
      return { grow: 1, shrink: 1 };
    case 'Custom':
      return {
        grow: Math.max(0, flex.growRatio),
        shrink: Math.max(0, flex.shrinkRatio),
      };
    case 'None':
    default:
      return { grow: 0, shrink: 0 };
  }
}

export function solveFlexLayout(
  containerSize: { width: number; height: number },
  items: FlexItemInput[],
  padding?: number | Partial<FlexPadding>,
  gap = 0,
  options: FlexLayoutOptions = {},
): FlexLayoutResult {
  const pad = normalizePadding(padding);
  const fillDirection = options.fillDirection ?? 'Horizontal';
  const defaultAlign = options.defaultItemLineAlignment ?? 'Start';
  const isHorizontal = fillDirection === 'Horizontal';

  const innerWidth = Math.max(0, containerSize.width - pad.left - pad.right);
  const innerHeight = Math.max(0, containerSize.height - pad.top - pad.bottom);
  const mainContainer = isHorizontal ? innerWidth : innerHeight;
  const crossContainer = isHorizontal ? innerHeight : innerWidth;
  const totalGap = items.length > 1 ? Math.max(0, gap) * (items.length - 1) : 0;

  interface WorkItem {
    input: FlexItemInput;
    index: number;
    flex: UIFlexItemSpec;
    grow: number;
    shrink: number;
    baseMain: number;
    baseCross: number;
    minMain: number;
    maxMain: number;
    main: number;
    frozen: boolean;
  }

  const work: WorkItem[] = items.map((input, index) => {
    const flex = createUIFlexItem(input.flex);
    const { grow, shrink } = effectiveFlexRatios(flex);
    const baseMain = Math.max(0, isHorizontal ? input.baseSize.width : input.baseSize.height);
    const baseCross = Math.max(0, isHorizontal ? input.baseSize.height : input.baseSize.width);
    const minMain = Math.max(
      0,
      isHorizontal ? (input.minSize?.width ?? 0) : (input.minSize?.height ?? 0),
    );
    const maxMain = isHorizontal
      ? (input.maxSize?.width ?? Number.POSITIVE_INFINITY)
      : (input.maxSize?.height ?? Number.POSITIVE_INFINITY);
    return {
      input,
      index,
      flex,
      grow,
      shrink,
      baseMain,
      baseCross,
      minMain,
      maxMain,
      main: Math.min(maxMain, Math.max(minMain, baseMain)),
      frozen: false,
    };
  });

  const baseSum = work.reduce((acc, w) => acc + w.main, 0);
  const initialFree = mainContainer - totalGap - baseSum;

  if (initialFree > 0) {
    for (let iter = 0; iter < work.length; iter += 1) {
      const unfrozen = work.filter((w) => !w.frozen && w.grow > 0);
      if (unfrozen.length === 0) break;
      const used = work.reduce((acc, w) => acc + w.main, 0);
      const remaining = mainContainer - totalGap - used;
      if (remaining <= 1e-6) break;
      const totalGrow = unfrozen.reduce((acc, w) => acc + w.grow, 0);
      if (totalGrow <= 0) break;

      let clampedAny = false;
      for (const item of unfrozen) {
        const nextMain = item.main + (remaining * item.grow) / totalGrow;
        if (nextMain >= item.maxMain) {
          item.main = item.maxMain;
          item.frozen = true;
          clampedAny = true;
        }
      }
      if (!clampedAny) {
        for (const item of unfrozen) {
          item.main += (remaining * item.grow) / totalGrow;
        }
        break;
      }
    }
  } else if (initialFree < 0) {
    for (let iter = 0; iter < work.length; iter += 1) {
      const unfrozen = work.filter((w) => !w.frozen && w.shrink > 0);
      if (unfrozen.length === 0) break;
      const used = work.reduce((acc, w) => acc + w.main, 0);
      const deficit = used + totalGap - mainContainer;
      if (deficit <= 1e-6) break;
      const totalWeight = unfrozen.reduce((acc, w) => acc + w.shrink * Math.max(1, w.baseMain), 0);
      if (totalWeight <= 0) break;

      let clampedAny = false;
      for (const item of unfrozen) {
        const share = (deficit * (item.shrink * Math.max(1, item.baseMain))) / totalWeight;
        const nextMain = item.main - share;
        if (nextMain <= item.minMain) {
          item.main = item.minMain;
          item.frozen = true;
          clampedAny = true;
        }
      }
      if (!clampedAny) {
        for (const item of unfrozen) {
          const share = (deficit * (item.shrink * Math.max(1, item.baseMain))) / totalWeight;
          item.main = Math.max(item.minMain, item.main - share);
        }
        break;
      }
    }
  }

  let cursor = isHorizontal ? pad.left : pad.top;
  const crossStart = isHorizontal ? pad.top : pad.left;
  let usedCross = 0;

  const layoutItems: FlexLayoutItemResult[] = work.map((w) => {
    const resolvedAlign: ItemLineAlignment =
      w.flex.itemLineAlignment === 'Automatic' ? defaultAlign : w.flex.itemLineAlignment;

    let cross = w.baseCross;
    let crossOffset = 0;
    if (resolvedAlign === 'Stretch') {
      cross = crossContainer;
      crossOffset = 0;
    } else if (resolvedAlign === 'Center') {
      crossOffset = (crossContainer - cross) / 2;
    } else if (resolvedAlign === 'End') {
      crossOffset = crossContainer - cross;
    }

    usedCross = Math.max(usedCross, cross);

    const x = isHorizontal ? cursor : crossStart + crossOffset;
    const y = isHorizontal ? crossStart + crossOffset : cursor;
    const width = isHorizontal ? w.main : cross;
    const height = isHorizontal ? cross : w.main;

    cursor += w.main + Math.max(0, gap);

    return {
      id: w.input.id,
      index: w.index,
      x,
      y,
      width,
      height,
      mainSize: w.main,
      crossSize: cross,
      flexMode: w.flex.flexMode,
      growRatio: w.grow,
      shrinkRatio: w.shrink,
      itemLineAlignment: resolvedAlign,
    };
  });

  const usedMain = work.reduce((acc, w) => acc + w.main, 0) + totalGap;
  const freeSpace = mainContainer - usedMain;
  const contentSize = isHorizontal
    ? { width: usedMain + pad.left + pad.right, height: usedCross + pad.top + pad.bottom }
    : { width: usedCross + pad.left + pad.right, height: usedMain + pad.top + pad.bottom };

  return {
    items: layoutItems,
    usedMain,
    usedCross,
    freeSpace,
    contentSize,
  };
}

function isColor3(value: StylePropertyValue): value is Color3Value {
  return (
    typeof value === 'object' &&
    value !== null &&
    'r' in value &&
    'g' in value &&
    'b' in value &&
    typeof (value as Color3Value).r === 'number'
  );
}

function isUDim(value: StylePropertyValue): value is UDimValue {
  return (
    typeof value === 'object' &&
    value !== null &&
    'scale' in value &&
    'offset' in value &&
    !('x' in value)
  );
}

function isUDim2(value: StylePropertyValue): value is UDim2Value {
  return (
    typeof value === 'object' &&
    value !== null &&
    'x' in value &&
    'y' in value &&
    typeof (value as UDim2Value).x === 'object'
  );
}

function isVector2(value: StylePropertyValue): value is Vector2Value {
  return (
    typeof value === 'object' &&
    value !== null &&
    'x' in value &&
    'y' in value &&
    typeof (value as Vector2Value).x === 'number'
  );
}

function toByte(channel: number): number {
  const scaled = channel <= 1 ? channel * 255 : channel;
  return Math.max(0, Math.min(255, Math.round(scaled)));
}

function formatColor(color: Color3Value, transparency?: number): string {
  const r = toByte(color.r);
  const g = toByte(color.g);
  const b = toByte(color.b);
  if (typeof transparency === 'number' && transparency > 0) {
    const a = Math.max(0, Math.min(1, 1 - transparency));
    return `rgba(${r}, ${g}, ${b}, ${Number(a.toFixed(3))})`;
  }
  return `rgb(${r}, ${g}, ${b})`;
}

function formatUDim(u: UDimValue): string {
  if (u.scale === 0) return `${u.offset}px`;
  if (u.offset === 0) return `${Number((u.scale * 100).toFixed(4))}%`;
  const sign = u.offset >= 0 ? '+' : '-';
  return `calc(${Number((u.scale * 100).toFixed(4))}% ${sign} ${Math.abs(u.offset)}px)`;
}

export function toCssDeclarations(props: Record<string, StylePropertyValue>): string {
  const decls: string[] = [];
  const bgTransparency =
    typeof props.BackgroundTransparency === 'number' ? props.BackgroundTransparency : undefined;
  const textTransparency =
    typeof props.TextTransparency === 'number' ? props.TextTransparency : undefined;

  for (const [key, value] of Object.entries(props)) {
    if (value === undefined || value === null) continue;

    switch (key) {
      case 'BackgroundColor3':
        if (isColor3(value)) {
          decls.push(`background-color: ${formatColor(value, bgTransparency)}`);
        } else if (typeof value === 'string') {
          decls.push(`background-color: ${value}`);
        }
        break;
      case 'BackgroundTransparency':
        if (!('BackgroundColor3' in props) && typeof value === 'number') {
          decls.push(`--rbx-background-transparency: ${value}`);
        }
        break;
      case 'TextColor3':
        if (isColor3(value)) {
          decls.push(`color: ${formatColor(value, textTransparency)}`);
        } else if (typeof value === 'string') {
          decls.push(`color: ${value}`);
        }
        break;
      case 'TextTransparency':
        if (!('TextColor3' in props) && typeof value === 'number') {
          decls.push(`--rbx-text-transparency: ${value}`);
        }
        break;
      case 'TextSize':
        if (typeof value === 'number') {
          decls.push(`font-size: ${value}px`);
        }
        break;
      case 'BorderColor3':
        if (isColor3(value)) {
          decls.push(`border-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`border-color: ${value}`);
        }
        break;
      case 'BorderSizePixel':
        if (typeof value === 'number') {
          decls.push(`border-width: ${value}px`);
          if (value > 0) decls.push('border-style: solid');
        }
        break;
      case 'Color':
        if (isColor3(value)) {
          decls.push(`border-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`border-color: ${value}`);
        }
        break;
      case 'Thickness':
        if (typeof value === 'number') {
          decls.push(`border-width: ${value}px`);
          if (value > 0) decls.push('border-style: solid');
        }
        break;
      case 'Transparency':
        if (typeof value === 'number') {
          decls.push(`opacity: ${Number(Math.max(0, Math.min(1, 1 - value)).toFixed(3))}`);
        }
        break;
      case 'CornerRadius':
        if (isUDim(value)) {
          decls.push(`border-radius: ${formatUDim(value)}`);
        } else if (typeof value === 'number') {
          decls.push(`border-radius: ${value}px`);
        }
        break;
      case 'Size':
        if (isUDim2(value)) {
          decls.push(`width: ${formatUDim(value.x)}`);
          decls.push(`height: ${formatUDim(value.y)}`);
        }
        break;
      case 'Position':
        if (isUDim2(value)) {
          decls.push(`left: ${formatUDim(value.x)}`);
          decls.push(`top: ${formatUDim(value.y)}`);
        }
        break;
      case 'PaddingTop':
        if (isUDim(value)) decls.push(`padding-top: ${formatUDim(value)}`);
        else if (typeof value === 'number') decls.push(`padding-top: ${value}px`);
        break;
      case 'PaddingRight':
        if (isUDim(value)) decls.push(`padding-right: ${formatUDim(value)}`);
        else if (typeof value === 'number') decls.push(`padding-right: ${value}px`);
        break;
      case 'PaddingBottom':
        if (isUDim(value)) decls.push(`padding-bottom: ${formatUDim(value)}`);
        else if (typeof value === 'number') decls.push(`padding-bottom: ${value}px`);
        break;
      case 'PaddingLeft':
        if (isUDim(value)) decls.push(`padding-left: ${formatUDim(value)}`);
        else if (typeof value === 'number') decls.push(`padding-left: ${value}px`);
        break;
      case 'Visible':
        if (value === false) decls.push('display: none');
        break;
      case 'ZIndex':
        if (typeof value === 'number') decls.push(`z-index: ${value}`);
        break;
      case 'Rotation':
        if (typeof value === 'number') decls.push(`transform: rotate(${value}deg)`);
        break;
      case 'LayoutOrder':
        if (typeof value === 'number') decls.push(`order: ${value}`);
        break;
      case 'AnchorPoint':
        if (isVector2(value)) {
          decls.push(`transform-origin: ${value.x * 100}% ${value.y * 100}%`);
        }
        break;
      case 'ClipsDescendants':
        if (value === true) decls.push('overflow: hidden');
        break;
      case 'AutomaticSize':
        if (value === 'X') decls.push('width: fit-content');
        else if (value === 'Y') decls.push('height: fit-content');
        else if (value === 'XY') {
          decls.push('width: fit-content');
          decls.push('height: fit-content');
        }
        break;
      default:
        if (key.startsWith('--') || key.includes('-')) {
          decls.push(`${key}: ${String(value)}`);
        }
        break;
    }
  }

  return decls.join('; ');
}
