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
export type GuiState = 'Idle' | 'Hover' | 'Pressed' | 'NonInteractive';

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
  rules?: StyleRuleNode[];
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
  condition?: string;
  isActive: boolean;
  maxSize: Vector2Value;
  minSize: Vector2Value;
  preferredInput: PreferredInput;
  preferredTextSize: PreferredTextSize;
  reducedMotionEnabled: boolean;
  viewportDisplaySize: DisplaySize;
  rules?: StyleRuleNode[];
  queries?: StyleQueryNode[];
}

export interface StyleSheetNode {
  id: string;
  name: string;
  className: 'StyleSheet';
  rules: StyleRuleNode[];
  derives: StyleDeriveNode[];
  queries?: StyleQueryNode[];
  tokens?: Record<string, StylePropertyValue>;
  attributes?: Record<string, StylePropertyValue>;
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
  children?: GuiStyleNode[];
  styleLink?: StyleLinkNode | null;
  pseudoInstances?: Record<string, Record<string, StylePropertyValue>>;
  properties?: Record<string, StylePropertyValue>;
  guiState?: GuiState | string;
  activeStates?: Iterable<string>;
}

export interface StyleQueryContext {
  viewportSize?: Vector2Value;
  preferredInput?: PreferredInput;
  preferredTextSize?: PreferredTextSize;
  reducedMotionEnabled?: boolean;
  viewportDisplaySize?: DisplaySize;
}

export type SelectorCombinator = 'descendant' | 'child';

export interface AttributeSelector {
  name: string;
  operator: 'exists' | '=' | '!=' | '<' | '<=' | '>' | '>=';
  value?: string | number | boolean;
}

export interface CompoundSelector {
  universal: boolean;
  className: string | null;
  id: string | null;
  tags: string[];
  pseudoInstance: string | null;
  pseudoStates: string[];
  attributes?: AttributeSelector[];
  not?: CompoundSelector[];
  is?: CompoundSelector[];
  where?: CompoundSelector[];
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
  transitions?: Record<string, unknown>;
  pseudoTransitions?: Record<string, Record<string, unknown>>;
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
  flexAlignment?: UIFlexAlignment;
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
    ...(init.rules ? { rules: [...init.rules] } : {}),
  };
}

export const ROBLOX_STYLE_PSEUDO_STATES: readonly string[] = [
  'Idle',
  'Hover',
  'Pressed',
  'NonInteractive',
  'Selected',
  'first-child',
  'last-child',
  'only-child',
  'empty',
];

export const ROBLOX_STYLE_PSEUDO_INSTANCES: readonly string[] = [
  'UICorner',
  'UIStroke',
  'UIPadding',
  'UIGradient',
  'UIScale',
  'UIFlexItem',
  'UIDragDetector',
  'UIListLayout',
  'UIGridLayout',
  'UIPageLayout',
  'UITableLayout',
  'UIAspectRatioConstraint',
  'UISizeConstraint',
  'UITextSizeConstraint',
  'Placeholder',
];

const KNOWN_PSEUDO_STATES_LOWER = new Set(ROBLOX_STYLE_PSEUDO_STATES.map((s) => s.toLowerCase()));
const KNOWN_PSEUDO_INSTANCES_SET = new Set(ROBLOX_STYLE_PSEUDO_INSTANCES);

export interface StyleRuleValidationResult {
  valid: boolean;
  error: string;
  warnings: string[];
}

/**
 * Validates a StyleRule's selector and property token references against
 * Roblox Studio 0.751 pseudo-states, pseudo-instances, and optional token map.
 */
export function validateStyleRule(
  rule: StyleRuleNode,
  tokens?: Record<string, StylePropertyValue>,
): StyleRuleValidationResult {
  const parsed = parseSelector(rule.selector);
  if (parsed.error) {
    return { valid: false, error: parsed.error, warnings: [] };
  }
  const warnings: string[] = [];
  const checkCompound = (c: CompoundSelector): void => {
    if (c.pseudoInstance && !KNOWN_PSEUDO_INSTANCES_SET.has(c.pseudoInstance)) {
      warnings.push(`Unknown pseudo-instance "::${c.pseudoInstance}"`);
    }
    for (const st of c.pseudoStates) {
      if (!KNOWN_PSEUDO_STATES_LOWER.has(st.toLowerCase())) {
        warnings.push(`Unknown pseudo-state ":${st}"`);
      }
    }
    if (c.not) {
      for (const neg of c.not) checkCompound(neg);
    }
    if (c.is) {
      for (const sub of c.is) checkCompound(sub);
    }
    if (c.where) {
      for (const sub of c.where) checkCompound(sub);
    }
  };
  for (const sel of parsed.selectors) {
    for (const seg of sel.segments) {
      checkCompound(seg.compound);
    }
  }
  if (tokens) {
    for (const [prop, rawVal] of Object.entries(rule.properties)) {
      if (typeof rawVal === 'string' && rawVal.startsWith('$')) {
        const seen = new Set<string>();
        let curr: StylePropertyValue = rawVal;
        while (typeof curr === 'string' && curr.startsWith('$')) {
          const key = curr.slice(1).trim();
          if (!key || !Object.prototype.hasOwnProperty.call(tokens, key)) {
            warnings.push(`Unresolved token "${curr}" on property "${prop}"`);
            break;
          }
          if (seen.has(key)) {
            warnings.push(`Cyclic token reference "${curr}" on property "${prop}"`);
            break;
          }
          seen.add(key);
          curr = tokens[key];
        }
      }
    }
  }
  return { valid: true, error: '', warnings };
}

export function setStyleRuleSelector(rule: StyleRuleNode, selector: string): StyleRuleNode {
  rule.selector = selector;
  rule.selectorError = selector ? parseSelector(selector).error : '';
  return rule;
}

export function getStyleRuleProperties(rule: StyleRuleNode): Record<string, StylePropertyValue> {
  return { ...rule.properties };
}

export function setStyleRuleProperty(
  rule: StyleRuleNode,
  name: string,
  value: StylePropertyValue | undefined,
): StyleRuleNode {
  if (value === undefined) {
    delete rule.properties[name];
  } else {
    rule.properties[name] = value;
  }
  return rule;
}

export function setStyleRuleProperties(
  rule: StyleRuleNode,
  properties: Record<string, StylePropertyValue | undefined>,
): StyleRuleNode {
  for (const [k, v] of Object.entries(properties)) {
    setStyleRuleProperty(rule, k, v);
  }
  return rule;
}

export function getStyleSheetRules(sheet: StyleSheetNode): StyleRuleNode[] {
  return [...sheet.rules];
}

export function getStyleSheetDerives(sheet: StyleSheetNode): StyleDeriveNode[] {
  return [...sheet.derives];
}

export function setStyleSheetDerives(
  sheet: StyleSheetNode,
  derives: StyleDeriveNode[],
): StyleSheetNode {
  sheet.derives = [...derives];
  return sheet;
}

export function getStyleSheetToken(
  sheet: StyleSheetNode,
  name: string,
): StylePropertyValue | undefined {
  if (sheet.tokens && Object.prototype.hasOwnProperty.call(sheet.tokens, name)) {
    return sheet.tokens[name];
  }
  if (sheet.attributes && Object.prototype.hasOwnProperty.call(sheet.attributes, name)) {
    return sheet.attributes[name];
  }
  return undefined;
}

export function setStyleSheetToken(
  sheet: StyleSheetNode,
  name: string,
  value: StylePropertyValue | undefined,
): StyleSheetNode {
  if (value === undefined) {
    if (sheet.tokens) delete sheet.tokens[name];
    if (sheet.attributes) delete sheet.attributes[name];
  } else {
    (sheet.tokens ??= {})[name] = value;
  }
  return sheet;
}

export function getStyleSheetTokens(sheet: StyleSheetNode): Record<string, StylePropertyValue> {
  return { ...(sheet.attributes ?? {}), ...(sheet.tokens ?? {}) };
}

function clonePropertyValue(value: StylePropertyValue): StylePropertyValue {
  if (value === null || typeof value !== 'object') return value;
  if (Array.isArray(value)) return value.map((item) => clonePropertyValue(item as StylePropertyValue));
  const out: Record<string, unknown> = {};
  for (const [k, v] of Object.entries(value)) {
    out[k] = clonePropertyValue(v as StylePropertyValue);
  }
  return out;
}

export function cloneStyleRule(rule: StyleRuleNode, newId?: string): StyleRuleNode {
  const properties: Record<string, StylePropertyValue> = {};
  for (const [k, v] of Object.entries(rule.properties)) {
    properties[k] = clonePropertyValue(v);
  }
  const cloned: StyleRuleNode = {
    id: newId ?? rule.id,
    name: rule.name,
    className: 'StyleRule',
    index: rule.index,
    priority: rule.priority,
    selector: rule.selector,
    selectorError: rule.selectorError,
    properties,
  };
  if (rule.propertyTransitions) {
    cloned.propertyTransitions = clonePropertyValue(rule.propertyTransitions) as Record<string, unknown>;
  }
  if (rule.rules) {
    cloned.rules = rule.rules.map((child) => cloneStyleRule(child));
  }
  return cloned;
}

export function cloneStyleQuery(query: StyleQueryNode, newId?: string): StyleQueryNode {
  const cloned: StyleQueryNode = {
    id: newId ?? query.id,
    name: query.name,
    className: 'StyleQuery',
    aspectRatioRange: { ...query.aspectRatioRange },
    ...(query.condition !== undefined ? { condition: query.condition } : {}),
    isActive: query.isActive,
    maxSize: { ...query.maxSize },
    minSize: { ...query.minSize },
    preferredInput: query.preferredInput,
    preferredTextSize: query.preferredTextSize,
    reducedMotionEnabled: query.reducedMotionEnabled,
    viewportDisplaySize: query.viewportDisplaySize,
  };
  if (query.rules) {
    cloned.rules = query.rules.map((r) => cloneStyleRule(r));
  }
  if (query.queries) {
    cloned.queries = query.queries.map((q) => cloneStyleQuery(q));
  }
  return cloned;
}

export function cloneStyleSheet(sheet: StyleSheetNode, newId?: string): StyleSheetNode {
  const cloned: StyleSheetNode = {
    id: newId ?? sheet.id,
    name: sheet.name,
    className: 'StyleSheet',
    rules: sheet.rules.map((r) => cloneStyleRule(r)),
    derives: sheet.derives.map((d) => ({ ...d })),
  };
  if (sheet.queries) {
    cloned.queries = sheet.queries.map((q) => cloneStyleQuery(q));
  }
  if (sheet.tokens) {
    cloned.tokens = {};
    for (const [k, v] of Object.entries(sheet.tokens)) {
      cloned.tokens[k] = clonePropertyValue(v);
    }
  }
  if (sheet.attributes) {
    cloned.attributes = {};
    for (const [k, v] of Object.entries(sheet.attributes)) {
      cloned.attributes[k] = clonePropertyValue(v);
    }
  }
  return cloned;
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
    ...(init.attributes ? { attributes: { ...init.attributes } } : {}),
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
    ...(init.condition !== undefined ? { condition: init.condition } : {}),
    isActive: init.isActive ?? false,
    maxSize: init.maxSize ?? { x: Number.POSITIVE_INFINITY, y: Number.POSITIVE_INFINITY },
    minSize: init.minSize ?? { x: 0, y: 0 },
    preferredInput: init.preferredInput ?? 'KeyboardAndMouse',
    preferredTextSize: init.preferredTextSize ?? 'Medium',
    reducedMotionEnabled: init.reducedMotionEnabled ?? false,
    viewportDisplaySize: init.viewportDisplaySize ?? 'Small',
    ...(init.rules ? { rules: [...init.rules] } : {}),
    ...(init.queries ? { queries: [...init.queries] } : {}),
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

const GUI_CLASS_SUPERCLASS: Record<string, string> = {
  GuiBase: 'Instance',
  GuiBase2d: 'GuiBase',
  GuiObject: 'GuiBase2d',
  Frame: 'GuiObject',
  ScrollingFrame: 'GuiObject',
  CanvasGroup: 'GuiObject',
  ViewportFrame: 'GuiObject',
  VideoFrame: 'GuiObject',
  TextLabel: 'GuiObject',
  TextBox: 'GuiObject',
  ImageLabel: 'GuiObject',
  GuiButton: 'GuiObject',
  TextButton: 'GuiButton',
  ImageButton: 'GuiButton',
  LayerCollector: 'GuiBase2d',
  ScreenGui: 'LayerCollector',
  BillboardGui: 'LayerCollector',
  SurfaceGuiBase: 'LayerCollector',
  SurfaceGui: 'SurfaceGuiBase',
  AdGui: 'SurfaceGuiBase',
  PluginGui: 'LayerCollector',
  DockWidgetPluginGui: 'PluginGui',
  QWidgetPluginGui: 'PluginGui',
  UIBase: 'Instance',
  UIComponent: 'UIBase',
  UICorner: 'UIComponent',
  UIStroke: 'UIComponent',
  UIPadding: 'UIComponent',
  UIGradient: 'UIComponent',
  UIScale: 'UIComponent',
  UIFlexItem: 'UIComponent',
  UIDragDetector: 'UIComponent',
  UILayout: 'UIComponent',
  UIGridStyleLayout: 'UILayout',
  UIListLayout: 'UIGridStyleLayout',
  UIGridLayout: 'UIGridStyleLayout',
  UIPageLayout: 'UIGridStyleLayout',
  UITableLayout: 'UIGridStyleLayout',
  UIConstraint: 'UIComponent',
  UIAspectRatioConstraint: 'UIConstraint',
  UISizeConstraint: 'UIConstraint',
  UITextSizeConstraint: 'UIConstraint',
  StyleBase: 'Instance',
  StyleSheet: 'StyleBase',
  StyleRule: 'StyleBase',
  StyleDerive: 'StyleBase',
  StyleLink: 'StyleBase',
  StyleQuery: 'StyleBase',
};

/**
 * Checks whether a GUI/Styling className inherits from targetClass (Roblox Instance:IsA semantics).
 */
export function isGuiClassA(nodeClass: string, targetClass: string): boolean {
  if (nodeClass === targetClass) return true;
  let current: string | undefined = GUI_CLASS_SUPERCLASS[nodeClass];
  let depth = 0;
  while (current && depth < 16) {
    if (current === targetClass) return true;
    current = GUI_CLASS_SUPERCLASS[current];
    depth += 1;
  }
  return false;
}

const IDENT_CHAR_RE = /[A-Za-z0-9_-]/;
const SELECTOR_CACHE_MAX = 1024;
const selectorParseCache = new Map<string, ParseSelectorResult>();

export function clearSelectorParseCache(): void {
  selectorParseCache.clear();
}

export function getSelectorParseCacheSize(): number {
  return selectorParseCache.size;
}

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

function parseAttributeSelector(
  token: string,
  start: number,
): { attr: AttributeSelector | null; next: number; error: string } {
  let i = start + 1; // skip '['
  while (i < token.length && /\s/.test(token[i])) i += 1;
  const nameIdent = readIdent(token, i);
  if (!nameIdent.value) {
    return { attr: null, next: i, error: `Empty attribute selector in "${token}"` };
  }
  i = nameIdent.next;
  while (i < token.length && /\s/.test(token[i])) i += 1;

  if (i < token.length && token[i] === ']') {
    return { attr: { name: nameIdent.value, operator: 'exists' }, next: i + 1, error: '' };
  }

  let operator: '=' | '!=' | '<' | '<=' | '>' | '>=';
  if (token[i] === '=') {
    operator = '=';
    i += 1;
  } else if (token[i] === '!' && token[i + 1] === '=') {
    operator = '!=';
    i += 2;
  } else if (token[i] === '<' && token[i + 1] === '=') {
    operator = '<=';
    i += 2;
  } else if (token[i] === '<') {
    operator = '<';
    i += 1;
  } else if (token[i] === '>' && token[i + 1] === '=') {
    operator = '>=';
    i += 2;
  } else if (token[i] === '>') {
    operator = '>';
    i += 1;
  } else {
    return {
      attr: null,
      next: i,
      error: `Expected '=', '!=', '<', '<=', '>' or '>=' in attribute selector "${token}"`,
    };
  }

  while (i < token.length && /\s/.test(token[i])) i += 1;
  if (i >= token.length || token[i] === ']') {
    return { attr: null, next: i, error: `Missing attribute value in "${token}"` };
  }

  let value: string | number | boolean;
  if (token[i] === '"' || token[i] === "'") {
    const quote = token[i];
    i += 1;
    let str = '';
    let closed = false;
    while (i < token.length) {
      if (token[i] === '\\' && i + 1 < token.length) {
        str += token[i + 1];
        i += 2;
        continue;
      }
      if (token[i] === quote) {
        closed = true;
        i += 1;
        break;
      }
      str += token[i];
      i += 1;
    }
    if (!closed) {
      return { attr: null, next: i, error: `Unterminated string in attribute selector "${token}"` };
    }
    value = str;
  } else {
    const valStart = i;
    while (i < token.length && token[i] !== ']' && !/\s/.test(token[i])) {
      i += 1;
    }
    const rawVal = token.slice(valStart, i);
    if (rawVal === 'true') value = true;
    else if (rawVal === 'false') value = false;
    else if (/^-?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?$/.test(rawVal)) value = Number(rawVal);
    else value = rawVal;
  }

  while (i < token.length && /\s/.test(token[i])) i += 1;
  if (token[i] !== ']') {
    return { attr: null, next: i, error: `Unclosed attribute selector in "${token}"` };
  }
  return { attr: { name: nameIdent.value, operator, value }, next: i + 1, error: '' };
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
      if (i !== 0 || compound.className !== null || compound.universal) {
        return { compound, error: `Unexpected '*' in selector "${token}"` };
      }
      compound.universal = true;
      i += 1;
      continue;
    }

    if (ch === '[') {
      const parsedAttr = parseAttributeSelector(token, i);
      if (parsedAttr.error || !parsedAttr.attr) {
        return { compound, error: parsedAttr.error };
      }
      (compound.attributes ??= []).push(parsedAttr.attr);
      i = parsedAttr.next;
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
      if (compound.id !== null) {
        return { compound, error: `Duplicate name selector in "${token}"` };
      }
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
        if (compound.pseudoInstance !== null) {
          return { compound, error: `Duplicate pseudo-instance selector in "${token}"` };
        }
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
      const lowerPseudo = ident.value.toLowerCase();
      if (
        (lowerPseudo === 'not' || lowerPseudo === 'is' || lowerPseudo === 'where') &&
        token[ident.next] === '('
      ) {
        let j = ident.next + 1;
        let depth = 1;
        let bDepth = 0;
        let q: string | null = null;
        while (j < token.length && depth > 0) {
          const c = token[j];
          if (q) {
            if (c === '\\') {
              j += 2;
              continue;
            }
            if (c === q) q = null;
            j += 1;
            continue;
          }
          if (c === '"' || c === "'") q = c;
          else if (c === '[') bDepth += 1;
          else if (c === ']') bDepth = Math.max(0, bDepth - 1);
          else if (bDepth === 0 && c === '(') depth += 1;
          else if (bDepth === 0 && c === ')') depth -= 1;
          if (depth > 0) j += 1;
        }
        if (depth !== 0) {
          return { compound, error: `Unclosed ':${lowerPseudo}(...)' selector in "${token}"` };
        }
        const innerRaw = token.slice(ident.next + 1, j).trim();
        if (!innerRaw) {
          return { compound, error: `Empty ':${lowerPseudo}()' selector in "${token}"` };
        }
        const innerSplit = splitSelectorList(innerRaw);
        if (innerSplit.error) {
          return { compound, error: innerSplit.error };
        }
        for (const innerPart of innerSplit.parts) {
          const innerParsed = parseCompound(innerPart);
          if (innerParsed.error) {
            return { compound, error: innerParsed.error };
          }
          if (lowerPseudo === 'not' && innerParsed.compound.not && innerParsed.compound.not.length > 0) {
            return { compound, error: `Nested ':not()' is not allowed in "${token}"` };
          }
          if (innerParsed.compound.pseudoInstance !== null) {
            return {
              compound,
              error: `Pseudo-instance "::${innerParsed.compound.pseudoInstance}" is not allowed inside ':${lowerPseudo}()' in "${token}"`,
            };
          }
          if (lowerPseudo === 'not') (compound.not ??= []).push(innerParsed.compound);
          else if (lowerPseudo === 'is') (compound.is ??= []).push(innerParsed.compound);
          else (compound.where ??= []).push(innerParsed.compound);
        }
        i = j + 1;
        continue;
      }
      compound.pseudoStates.push(ident.value);
      i = ident.next;
      continue;
    }

    if (isIdentChar(ch)) {
      const ident = readIdent(token, i);
      if (i !== 0 || compound.className !== null || compound.universal) {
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

function computeCompoundSpecificity(c: CompoundSelector): SelectorSpecificity {
  let ids = c.id !== null ? 1 : 0;
  let classesAndStates = c.tags.length + c.pseudoStates.length + (c.attributes?.length ?? 0);
  let typesAndPseudos = (c.className !== null ? 1 : 0) + (c.pseudoInstance !== null ? 1 : 0);

  const addMaxList = (list: CompoundSelector[] | undefined): void => {
    if (!list || list.length === 0) return;
    let best: SelectorSpecificity | null = null;
    for (const item of list) {
      const spec = computeCompoundSpecificity(item);
      if (!best || compareSpecificity(spec, best) > 0) {
        best = spec;
      }
    }
    if (best) {
      ids += best.ids;
      classesAndStates += best.classesAndStates;
      typesAndPseudos += best.typesAndPseudos;
    }
  };

  addMaxList(c.not);
  addMaxList(c.is);
  // CSS Selectors Level 4: :where(...) always contributes 0 specificity.

  return {
    ids,
    classesAndStates,
    typesAndPseudos,
    score: ids * 10000 + classesAndStates * 100 + typesAndPseudos,
  };
}

export function computeSelectorSpecificity(segments: SelectorSegment[]): SelectorSpecificity {
  let ids = 0;
  let classesAndStates = 0;
  let typesAndPseudos = 0;

  for (const seg of segments) {
    const sub = computeCompoundSpecificity(seg.compound);
    ids += sub.ids;
    classesAndStates += sub.classesAndStates;
    typesAndPseudos += sub.typesAndPseudos;
  }

  const score = ids * 10000 + classesAndStates * 100 + typesAndPseudos;
  return { ids, classesAndStates, typesAndPseudos, score };
}

export function compareSpecificity(a: SelectorSpecificity, b: SelectorSpecificity): number {
  if (a.ids !== b.ids) return a.ids - b.ids;
  if (a.classesAndStates !== b.classesAndStates) return a.classesAndStates - b.classesAndStates;
  return a.typesAndPseudos - b.typesAndPseudos;
}

function splitSelectorList(raw: string): { parts: string[]; error: string } {
  const parts: string[] = [];
  let start = 0;
  let bracketDepth = 0;
  let parenDepth = 0;
  let quote: string | null = null;

  for (let i = 0; i < raw.length; i += 1) {
    const ch = raw[i];
    if (quote) {
      if (ch === '\\') {
        i += 1;
        continue;
      }
      if (ch === quote) quote = null;
      continue;
    }
    if (ch === '"' || ch === "'") {
      quote = ch;
    } else if (ch === '[') {
      bracketDepth += 1;
    } else if (ch === ']') {
      bracketDepth = Math.max(0, bracketDepth - 1);
    } else if (ch === '(' && bracketDepth === 0) {
      parenDepth += 1;
    } else if (ch === ')' && bracketDepth === 0) {
      parenDepth = Math.max(0, parenDepth - 1);
    } else if (ch === ',' && bracketDepth === 0 && parenDepth === 0) {
      const piece = raw.slice(start, i).trim();
      if (!piece) {
        return { parts: [], error: `Empty selector in comma-separated list "${raw}"` };
      }
      parts.push(piece);
      start = i + 1;
    }
  }

  const tail = raw.slice(start).trim();
  if (!tail) {
    return { parts: [], error: `Empty selector in comma-separated list "${raw}"` };
  }
  parts.push(tail);
  return { parts, error: '' };
}

function parseComplexSelector(raw: string): { parsed: ParsedComplexSelector | null; error: string } {
  const trimmed = raw.trim();
  if (!trimmed) {
    return { parsed: null, error: 'Empty selector' };
  }

  let bracketDepth = 0;
  let parenDepth = 0;
  let quote: string | null = null;
  const tokens: Array<{ kind: 'compound' | 'child' | 'descendant'; value: string }> = [];
  let i = 0;
  while (i < trimmed.length) {
    while (i < trimmed.length && /\s/.test(trimmed[i])) i += 1;
    if (i >= trimmed.length) break;

    if (trimmed[i] === '>') {
      if (trimmed[i + 1] === '>') {
        if (trimmed[i + 2] === '>') {
          return { parsed: null, error: `Invalid '>>>' combinator in "${trimmed}"` };
        }
        tokens.push({ kind: 'descendant', value: '>>' });
        i += 2;
      } else {
        tokens.push({ kind: 'child', value: '>' });
        i += 1;
      }
      continue;
    }

    const start = i;
    bracketDepth = 0;
    parenDepth = 0;
    quote = null;
    while (i < trimmed.length) {
      const ch = trimmed[i];
      if (quote) {
        if (ch === '\\') {
          i += 2;
          continue;
        }
        if (ch === quote) quote = null;
        i += 1;
        continue;
      }
      if (ch === '"' || ch === "'") {
        quote = ch;
        i += 1;
        continue;
      }
      if (ch === '[') {
        bracketDepth += 1;
        i += 1;
        continue;
      }
      if (ch === ']') {
        bracketDepth = Math.max(0, bracketDepth - 1);
        i += 1;
        continue;
      }
      if (ch === '(' && bracketDepth === 0) {
        parenDepth += 1;
        i += 1;
        continue;
      }
      if (ch === ')' && bracketDepth === 0) {
        parenDepth = Math.max(0, parenDepth - 1);
        i += 1;
        continue;
      }
      if (bracketDepth === 0 && parenDepth === 0 && (/\s/.test(ch) || ch === '>')) {
        break;
      }
      i += 1;
    }
    tokens.push({ kind: 'compound', value: trimmed.slice(start, i) });
  }

  if (bracketDepth !== 0 || parenDepth !== 0 || quote !== null) {
    return { parsed: null, error: `Unclosed delimiter in selector "${trimmed}"` };
  }

  if (tokens.length === 0) {
    return { parsed: null, error: 'Empty selector' };
  }

  const segments: SelectorSegment[] = [];
  let pendingCombinator: SelectorCombinator | null = null;

  for (const tok of tokens) {
    if (tok.kind === 'child' || tok.kind === 'descendant') {
      if (segments.length === 0 || pendingCombinator !== null) {
        return { parsed: null, error: `Invalid '${tok.value}' combinator in "${trimmed}"` };
      }
      pendingCombinator = tok.kind;
      continue;
    }

    const { compound, error } = parseCompound(tok.value);
    if (error) {
      return { parsed: null, error };
    }
    if (
      !compound.universal &&
      compound.className === null &&
      compound.id === null &&
      compound.tags.length === 0 &&
      compound.pseudoInstance === null &&
      compound.pseudoStates.length === 0 &&
      (!compound.attributes || compound.attributes.length === 0) &&
      (!compound.not || compound.not.length === 0) &&
      (!compound.is || compound.is.length === 0) &&
      (!compound.where || compound.where.length === 0)
    ) {
      return { parsed: null, error: `Empty selector segment in "${trimmed}"` };
    }
    const combinator: SelectorCombinator | null =
      segments.length === 0 ? null : (pendingCombinator ?? 'descendant');
    segments.push({ combinator, compound });
    pendingCombinator = null;
  }

  if (pendingCombinator !== null) {
    const sym = pendingCombinator === 'child' ? '>' : '>>';
    return { parsed: null, error: `Dangling '${sym}' combinator in "${trimmed}"` };
  }

  for (let s = 0; s < segments.length - 1; s += 1) {
    if (segments[s].compound.pseudoInstance !== null) {
      return {
        parsed: null,
        error: `Pseudo-instance "::${segments[s].compound.pseudoInstance}" is only allowed on the final selector segment in "${trimmed}"`,
      };
    }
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
  const cached = selectorParseCache.get(selector);
  if (cached) return cached;

  const trimmed = selector.trim();
  let result: ParseSelectorResult;
  if (!trimmed) {
    result = { selectors: [], error: 'Selector cannot be empty' };
  } else {
    const split = splitSelectorList(trimmed);
    if (split.error || split.parts.length === 0) {
      result = { selectors: [], error: split.error || 'Selector cannot be empty' };
    } else {
      const selectors: ParsedComplexSelector[] = [];
      let err = '';
      for (const part of split.parts) {
        const { parsed, error } = parseComplexSelector(part);
        if (error || !parsed) {
          err = error || `Invalid selector "${part}"`;
          break;
        }
        selectors.push(parsed);
      }
      result = err ? { selectors: [], error: err } : { selectors, error: '' };
    }
  }

  if (selectorParseCache.size >= SELECTOR_CACHE_MAX) {
    const oldestKey = selectorParseCache.keys().next().value;
    if (oldestKey !== undefined) selectorParseCache.delete(oldestKey);
  }
  selectorParseCache.set(selector, result);
  return result;
}

const EMPTY_STATE_SET: ReadonlySet<string> = new Set<string>();

function compoundNeedsStates(compound: CompoundSelector): boolean {
  if (compound.pseudoStates.length > 0) return true;
  if (compound.not) {
    for (const neg of compound.not) {
      if (compoundNeedsStates(neg)) return true;
    }
  }
  if (compound.is) {
    for (const sub of compound.is) {
      if (compoundNeedsStates(sub)) return true;
    }
  }
  if (compound.where) {
    for (const sub of compound.where) {
      if (compoundNeedsStates(sub)) return true;
    }
  }
  return false;
}

function normalizeStateSet(activeStates?: Iterable<string>): Set<string> {
  const set = new Set<string>();
  if (!activeStates) return set;
  for (const state of activeStates) {
    set.add(state.replace(/^:+/, '').toLowerCase());
  }
  return set;
}

function getNodeStateSet(node: GuiStyleNode, extraStates?: ReadonlySet<string>): ReadonlySet<string> {
  const hasNodeActive = node.activeStates !== undefined;
  const hasGuiState =
    (typeof node.guiState === 'string' && node.guiState.length > 0) ||
    (typeof node.properties?.GuiState === 'string' && node.properties.GuiState.length > 0);
  if (!hasNodeActive && !hasGuiState) {
    return extraStates ?? EMPTY_STATE_SET;
  }
  const set = new Set<string>();
  if (extraStates) {
    for (const s of extraStates) set.add(s);
  }
  if (node.activeStates) {
    for (const s of node.activeStates) {
      set.add(s.replace(/^:+/, '').toLowerCase());
    }
  }
  if (typeof node.guiState === 'string' && node.guiState.length > 0) {
    set.add(node.guiState.replace(/^:+/, '').toLowerCase());
  } else if (typeof node.properties?.GuiState === 'string' && node.properties.GuiState.length > 0) {
    set.add(node.properties.GuiState.replace(/^:+/, '').toLowerCase());
  }
  return set;
}

function matchCompound(
  compound: CompoundSelector,
  node: GuiStyleNode,
  stateSet: ReadonlySet<string>,
): boolean {
  if (compound.className !== null && !isGuiClassA(node.className, compound.className)) {
    return false;
  }
  if (compound.id !== null && node.name !== compound.id) {
    return false;
  }
  if (compound.tags.length > 0) {
    const nodeTags = node.tags;
    if (!nodeTags || nodeTags.length === 0) return false;
    for (const tag of compound.tags) {
      if (!nodeTags.includes(tag)) return false;
    }
  }
  if (compound.pseudoStates.length > 0) {
    for (const state of compound.pseudoStates) {
      const lower = state.toLowerCase();
      if (lower === 'first-child') {
        const siblings = node.parent?.children;
        if (!siblings || siblings.length === 0 || siblings[0] !== node) return false;
        continue;
      }
      if (lower === 'last-child') {
        const siblings = node.parent?.children;
        if (!siblings || siblings.length === 0 || siblings[siblings.length - 1] !== node) return false;
        continue;
      }
      if (lower === 'only-child') {
        const siblings = node.parent?.children;
        if (!siblings || siblings.length !== 1 || siblings[0] !== node) return false;
        continue;
      }
      if (lower === 'empty') {
        if (node.children && node.children.length > 0) return false;
        continue;
      }
      if (!stateSet.has(lower)) return false;
    }
  }
  if (compound.attributes && compound.attributes.length > 0) {
    const attrs = node.attributes;
    for (const attr of compound.attributes) {
      const hasAttr = attrs !== undefined && Object.prototype.hasOwnProperty.call(attrs, attr.name);
      const actual = hasAttr ? attrs[attr.name] : undefined;
      if (attr.operator === 'exists') {
        if (!hasAttr || actual === undefined || actual === null) return false;
      } else if (attr.operator === '=') {
        if (!hasAttr || actual !== attr.value) return false;
      } else if (attr.operator === '!=') {
        if (hasAttr && actual === attr.value) return false;
      } else {
        if (!hasAttr || typeof actual !== 'number' || typeof attr.value !== 'number') return false;
        if (Number.isNaN(actual) || Number.isNaN(attr.value)) return false;
        if (attr.operator === '<' && !(actual < attr.value)) return false;
        if (attr.operator === '<=' && !(actual <= attr.value)) return false;
        if (attr.operator === '>' && !(actual > attr.value)) return false;
        if (attr.operator === '>=' && !(actual >= attr.value)) return false;
      }
    }
  }
  if (compound.not && compound.not.length > 0) {
    for (const negated of compound.not) {
      if (matchCompound(negated, node, stateSet)) return false;
    }
  }
  if (compound.is && compound.is.length > 0) {
    let anyMatch = false;
    for (const sub of compound.is) {
      if (matchCompound(sub, node, stateSet)) {
        anyMatch = true;
        break;
      }
    }
    if (!anyMatch) return false;
  }
  if (compound.where && compound.where.length > 0) {
    let anyMatch = false;
    for (const sub of compound.where) {
      if (matchCompound(sub, node, stateSet)) {
        anyMatch = true;
        break;
      }
    }
    if (!anyMatch) return false;
  }
  return true;
}

function matchComplexFromRight(
  segments: SelectorSegment[],
  segIndex: number,
  node: GuiStyleNode,
  targetStates: ReadonlySet<string>,
  isTarget: boolean,
  visitedNodes: Set<GuiStyleNode> | null,
): boolean {
  const seg = segments[segIndex];
  const needsStates = compoundNeedsStates(seg.compound);
  const effectiveStates = !needsStates
    ? EMPTY_STATE_SET
    : isTarget
      ? targetStates
      : getNodeStateSet(node);
  if (!matchCompound(seg.compound, node, effectiveStates)) {
    return false;
  }
  if (segIndex === 0) {
    return true;
  }
  const visited = visitedNodes ?? new Set<GuiStyleNode>([node]);
  const combinator = seg.combinator;
  if (combinator === 'child') {
    const parent = node.parent ?? null;
    if (!parent || visited.has(parent)) return false;
    visited.add(parent);
    const matched = matchComplexFromRight(
      segments,
      segIndex - 1,
      parent,
      targetStates,
      false,
      visited,
    );
    visited.delete(parent);
    return matched;
  }
  // Descendant combinator: walk ancestors until one matches (with cycle guard).
  let ancestor = node.parent ?? null;
  const walked = new Set<GuiStyleNode>(visited);
  while (ancestor && !walked.has(ancestor)) {
    walked.add(ancestor);
    visited.add(ancestor);
    const matched = matchComplexFromRight(
      segments,
      segIndex - 1,
      ancestor,
      targetStates,
      false,
      visited,
    );
    visited.delete(ancestor);
    if (matched) {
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
  const baseStates = activeStates ? normalizeStateSet(activeStates) : EMPTY_STATE_SET;
  const targetStates = getNodeStateSet(node, baseStates);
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
    if (matchComplexFromRight(candidate.segments, lastIdx, node, targetStates, true, null)) {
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

function normalizeQueryEnumToken(raw: string | undefined): string {
  if (!raw) return '';
  const stripped = raw.trim().replace(/^["']|["']$/g, '').trim();
  const enumPrefix = /^Enum\.[A-Za-z0-9_]+\.(.+)$/i.exec(stripped);
  return (enumPrefix ? enumPrefix[1] : stripped).toLowerCase();
}

function evalQueryPredicate(
  name: string,
  args: string[],
  context: StyleQueryContext,
): boolean | null {
  const fn = name.toLowerCase();
  const vp = context.viewportSize;
  const num = (idx: number): number => {
    const raw = args[idx]?.trim();
    if (!raw) return Number.NaN;
    return Number(raw);
  };

  switch (fn) {
    case 'minsize': {
      if (args.length < 1) return null;
      const w = num(0);
      const h = args.length > 1 ? num(1) : 0;
      if (Number.isNaN(w) || Number.isNaN(h)) return null;
      if (!vp || Number.isNaN(vp.x) || Number.isNaN(vp.y)) return false;
      return vp.x >= w && vp.y >= h;
    }
    case 'maxsize': {
      if (args.length < 1) return null;
      const w = num(0);
      const h = args.length > 1 ? num(1) : Number.POSITIVE_INFINITY;
      if (Number.isNaN(w) || Number.isNaN(h)) return null;
      if (!vp || Number.isNaN(vp.x) || Number.isNaN(vp.y)) return false;
      return vp.x <= w && vp.y <= h;
    }
    case 'minwidth': {
      if (args.length < 1) return null;
      const w = num(0);
      if (Number.isNaN(w)) return null;
      if (!vp || Number.isNaN(vp.x)) return false;
      return vp.x >= w;
    }
    case 'maxwidth': {
      if (args.length < 1) return null;
      const w = num(0);
      if (Number.isNaN(w)) return null;
      if (!vp || Number.isNaN(vp.x)) return false;
      return vp.x <= w;
    }
    case 'minheight': {
      if (args.length < 1) return null;
      const h = num(0);
      if (Number.isNaN(h)) return null;
      if (!vp || Number.isNaN(vp.y)) return false;
      return vp.y >= h;
    }
    case 'maxheight': {
      if (args.length < 1) return null;
      const h = num(0);
      if (Number.isNaN(h)) return null;
      if (!vp || Number.isNaN(vp.y)) return false;
      return vp.y <= h;
    }
    case 'aspectratio': {
      if (args.length < 1) return null;
      const minR = num(0);
      const maxR = args.length > 1 ? num(1) : Number.POSITIVE_INFINITY;
      if (Number.isNaN(minR) || Number.isNaN(maxR)) return null;
      if (!vp || Number.isNaN(vp.x) || Number.isNaN(vp.y) || vp.y <= 0) return false;
      const ratio = vp.x / vp.y;
      return ratio >= minR && ratio <= maxR;
    }
    case 'minaspectratio': {
      if (args.length < 1) return null;
      const minR = num(0);
      if (Number.isNaN(minR)) return null;
      if (!vp || Number.isNaN(vp.x) || Number.isNaN(vp.y) || vp.y <= 0) return false;
      return vp.x / vp.y >= minR;
    }
    case 'maxaspectratio': {
      if (args.length < 1) return null;
      const maxR = num(0);
      if (Number.isNaN(maxR)) return null;
      if (!vp || Number.isNaN(vp.x) || Number.isNaN(vp.y) || vp.y <= 0) return false;
      return vp.x / vp.y <= maxR;
    }
    case 'preferredinput':
      if (args.length < 1 || !args[0].trim()) return null;
      return (
        context.preferredInput !== undefined &&
        normalizeQueryEnumToken(args[0]) === context.preferredInput.toLowerCase()
      );
    case 'preferredtextsize':
      if (args.length < 1 || !args[0].trim()) return null;
      return (
        context.preferredTextSize !== undefined &&
        normalizeQueryEnumToken(args[0]) === context.preferredTextSize.toLowerCase()
      );
    case 'reducedmotionenabled': {
      if (context.reducedMotionEnabled === undefined) return false;
      const expected = args.length === 0 ? true : normalizeQueryEnumToken(args[0]) !== 'false';
      return context.reducedMotionEnabled === expected;
    }
    case 'viewportdisplaysize':
      if (args.length < 1 || !args[0].trim()) return null;
      return (
        context.viewportDisplaySize !== undefined &&
        normalizeQueryEnumToken(args[0]) === context.viewportDisplaySize.toLowerCase()
      );
    default:
      return null;
  }
}

function evalQueryComparison(
  name: string,
  op: '==' | '!=' | '<' | '<=' | '>' | '>=',
  rawVal: string,
  context: StyleQueryContext,
): boolean | null {
  const key = name.toLowerCase();
  const val = normalizeQueryEnumToken(rawVal);
  const vp = context.viewportSize;

  const cmpNum = (actual: number | undefined): boolean => {
    const target = Number(rawVal.trim().replace(/^["']|["']$/g, ''));
    if (actual === undefined || Number.isNaN(actual) || Number.isNaN(target)) return false;
    switch (op) {
      case '==': return actual === target;
      case '!=': return actual !== target;
      case '<': return actual < target;
      case '<=': return actual <= target;
      case '>': return actual > target;
      case '>=': return actual >= target;
    }
  };

  switch (key) {
    case 'width':
    case 'minwidth':
    case 'maxwidth':
      return cmpNum(vp?.x);
    case 'height':
    case 'minheight':
    case 'maxheight':
      return cmpNum(vp?.y);
    case 'aspectratio':
      return cmpNum(vp && vp.y > 0 ? vp.x / vp.y : undefined);
    case 'preferredinput': {
      if (context.preferredInput === undefined) return false;
      const eq = context.preferredInput.toLowerCase() === val;
      return op === '==' ? eq : op === '!=' ? !eq : null;
    }
    case 'preferredtextsize': {
      if (context.preferredTextSize === undefined) return false;
      const eq = context.preferredTextSize.toLowerCase() === val;
      return op === '==' ? eq : op === '!=' ? !eq : null;
    }
    case 'viewportdisplaysize': {
      if (context.viewportDisplaySize === undefined) return false;
      const eq = context.viewportDisplaySize.toLowerCase() === val;
      return op === '==' ? eq : op === '!=' ? !eq : null;
    }
    case 'reducedmotionenabled': {
      if (context.reducedMotionEnabled === undefined) return false;
      const expected = val === 'true';
      const eq = context.reducedMotionEnabled === expected;
      return op === '==' ? eq : op === '!=' ? !eq : null;
    }
    default:
      return null;
  }
}

/**
 * Evaluates a Roblox Studio 0.751 StyleQuery.Condition boolean expression
 * (supports `and`, `or`, `not`, parentheses, functional predicates, and infix comparisons).
 */
export function evaluateStyleQueryCondition(
  condition: string,
  context: StyleQueryContext = {},
): boolean {
  const src = condition.trim();
  if (!src) return true;

  type Token =
    | { kind: 'lparen' }
    | { kind: 'rparen' }
    | { kind: 'and' }
    | { kind: 'or' }
    | { kind: 'not' }
    | { kind: 'pred'; name: string; args: string[] }
    | { kind: 'cmp'; name: string; op: '==' | '!=' | '<' | '<=' | '>' | '>='; val: string };

  const tokens: Token[] = [];
  let i = 0;
  while (i < src.length) {
    while (i < src.length && /\s/.test(src[i])) i += 1;
    if (i >= src.length) break;
    if (src[i] === '(') {
      tokens.push({ kind: 'lparen' });
      i += 1;
      continue;
    }
    if (src[i] === ')') {
      tokens.push({ kind: 'rparen' });
      i += 1;
      continue;
    }
    const ident = readIdent(src, i);
    if (!ident.value) return false;
    i = ident.next;
    const lower = ident.value.toLowerCase();
    if (lower === 'and') {
      tokens.push({ kind: 'and' });
      continue;
    }
    if (lower === 'or') {
      tokens.push({ kind: 'or' });
      continue;
    }
    if (lower === 'not') {
      tokens.push({ kind: 'not' });
      continue;
    }
    while (i < src.length && /\s/.test(src[i])) i += 1;
    if (src[i] === '(') {
      i += 1;
      const argStart = i;
      let depth = 1;
      while (i < src.length && depth > 0) {
        if (src[i] === '(') depth += 1;
        else if (src[i] === ')') depth -= 1;
        if (depth > 0) i += 1;
      }
      if (depth !== 0) return false;
      const rawArgs = src.slice(argStart, i);
      i += 1; // skip ')'
      const args = rawArgs.trim() ? rawArgs.split(',').map((s) => s.trim()) : [];
      tokens.push({ kind: 'pred', name: ident.value, args });
      continue;
    }
    let op: '==' | '!=' | '<' | '<=' | '>' | '>=' | null = null;
    if (src[i] === '=' && src[i + 1] === '=') {
      op = '==';
      i += 2;
    } else if (src[i] === '!' && src[i + 1] === '=') {
      op = '!=';
      i += 2;
    } else if (src[i] === '<' && src[i + 1] === '=') {
      op = '<=';
      i += 2;
    } else if (src[i] === '<') {
      op = '<';
      i += 1;
    } else if (src[i] === '>' && src[i + 1] === '=') {
      op = '>=';
      i += 2;
    } else if (src[i] === '>') {
      op = '>';
      i += 1;
    }
    if (!op) return false;
    while (i < src.length && /\s/.test(src[i])) i += 1;
    const valStart = i;
    if (src[i] === '"' || src[i] === "'") {
      const q = src[i];
      i += 1;
      while (i < src.length && src[i] !== q) i += 1;
      if (src[i] !== q) return false;
      i += 1;
    } else {
      while (i < src.length && !/\s/.test(src[i]) && src[i] !== ')') i += 1;
    }
    const val = src.slice(valStart, i);
    if (!val) return false;
    tokens.push({ kind: 'cmp', name: ident.value, op, val });
  }

  let pos = 0;
  let failed = false;
  function parseOr(): boolean {
    let left = parseAnd();
    while (pos < tokens.length && tokens[pos].kind === 'or') {
      pos += 1;
      const right = parseAnd();
      left = left || right;
    }
    return left;
  }
  function parseAnd(): boolean {
    let left = parseNot();
    while (pos < tokens.length && tokens[pos].kind === 'and') {
      pos += 1;
      const right = parseNot();
      left = left && right;
    }
    return left;
  }
  function parseNot(): boolean {
    if (pos < tokens.length && tokens[pos].kind === 'not') {
      pos += 1;
      return !parseNot();
    }
    return parsePrimary();
  }
  function parsePrimary(): boolean {
    const tok = tokens[pos];
    if (!tok) {
      failed = true;
      return false;
    }
    if (tok.kind === 'lparen') {
      pos += 1;
      const val = parseOr();
      if (tokens[pos]?.kind !== 'rparen') {
        failed = true;
        return false;
      }
      pos += 1;
      return val;
    }
    if (tok.kind === 'pred') {
      pos += 1;
      const val = evalQueryPredicate(tok.name, tok.args, context);
      if (val === null) {
        failed = true;
        return false;
      }
      return val;
    }
    if (tok.kind === 'cmp') {
      pos += 1;
      const val = evalQueryComparison(tok.name, tok.op, tok.val, context);
      if (val === null) {
        failed = true;
        return false;
      }
      return val;
    }
    failed = true;
    return false;
  }

  const result = parseOr();
  return !failed && pos === tokens.length ? result : false;
}

export function evaluateStyleQuery(query: StyleQueryNode, context: StyleQueryContext = {}): boolean {
  if (typeof query.condition === 'string' && query.condition.trim().length > 0) {
    return evaluateStyleQueryCondition(query.condition, context);
  }
  if (context.viewportSize) {
    const { x, y } = context.viewportSize;
    if (Number.isNaN(x) || Number.isNaN(y)) return false;
    if (x < query.minSize.x || y < query.minSize.y) return false;
    if (x > query.maxSize.x || y > query.maxSize.y) return false;
    const ratio = y > 0 ? x / y : x > 0 ? Number.POSITIVE_INFINITY : 0;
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

function formatCompoundSelector(c: CompoundSelector): string {
  let out = '';
  if (c.universal) out += '*';
  else if (c.className !== null) out += c.className;
  if (c.id !== null) out += `#${c.id}`;
  for (const tag of c.tags) out += `.${tag}`;
  if (c.attributes) {
    for (const attr of c.attributes) {
      if (attr.operator === 'exists') {
        out += `[${attr.name}]`;
      } else if (typeof attr.value === 'string') {
        out += `[${attr.name} ${attr.operator} "${attr.value.replace(/\\/g, '\\\\').replace(/"/g, '\\"')}"]`;
      } else {
        out += `[${attr.name} ${attr.operator} ${String(attr.value)}]`;
      }
    }
  }
  for (const st of c.pseudoStates) out += `:${st}`;
  if (c.not && c.not.length > 0) {
    out += `:not(${c.not.map(formatCompoundSelector).join(', ')})`;
  }
  if (c.is && c.is.length > 0) {
    out += `:is(${c.is.map(formatCompoundSelector).join(', ')})`;
  }
  if (c.where && c.where.length > 0) {
    out += `:where(${c.where.map(formatCompoundSelector).join(', ')})`;
  }
  if (c.pseudoInstance !== null) out += `::${c.pseudoInstance}`;
  return out;
}

/**
 * Serializes a parsed complex selector (or selector list) back to canonical Roblox selector syntax.
 */
export function formatSelector(
  parsed: ParsedComplexSelector | ParseSelectorResult,
  options: { descendantCombinator?: '>>' | ' ' } = {},
): string {
  const desc = options.descendantCombinator === ' ' ? ' ' : ' >> ';
  const list = 'segments' in parsed ? [parsed] : parsed.selectors;
  return list
    .map((sel) =>
      sel.segments
        .map((seg, idx) => {
          const text = formatCompoundSelector(seg.compound);
          if (idx === 0) return text;
          return seg.combinator === 'child' ? ` > ${text}` : `${desc}${text}`;
        })
        .join(''),
    )
    .join(', ');
}

function toSheetMap(
  sheets: StyleSheetNode[],
  extra?: Map<string, StyleSheetNode> | Record<string, StyleSheetNode>,
): Map<string, StyleSheetNode> {
  const map = new Map<string, StyleSheetNode>();
  const register = (sheet: StyleSheetNode): void => {
    if (map.has(sheet.id)) return;
    map.set(sheet.id, sheet);
    for (const derive of sheet.derives) {
      if (derive.styleSheet) register(derive.styleSheet);
    }
  };
  for (const sheet of sheets) {
    register(sheet);
  }
  if (extra instanceof Map) {
    for (const [k, v] of extra.entries()) {
      map.set(k, v);
      for (const derive of v.derives) {
        if (derive.styleSheet) register(derive.styleSheet);
      }
    }
  } else if (extra) {
    for (const [k, v] of Object.entries(extra)) {
      map.set(k, v);
      for (const derive of v.derives) {
        if (derive.styleSheet) register(derive.styleSheet);
      }
    }
  }
  return map;
}

export interface CollectedSheetsResult {
  orderedSheets: StyleSheetNode[];
  cyclesDetected: string[];
}

function safeSortNumber(value: number, fallback = 0): number {
  return Number.isFinite(value) ? value : fallback;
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

    if (!sheetMap.has(sheet.id)) {
      sheetMap.set(sheet.id, sheet);
    }

    visiting.add(sheet.id);
    const derives = [...sheet.derives].sort((a, b) => {
      const pa = safeSortNumber(a.priority, 0);
      const pb = safeSortNumber(b.priority, 0);
      if (pa !== pb) return pa - pb;
      return safeSortNumber(a.index, -1) - safeSortNumber(b.index, -1);
    });

    for (const derive of derives) {
      if (derive.styleSheetId && visiting.has(derive.styleSheetId)) {
        cyclesDetected.push(`${sheet.id}->${derive.styleSheetId}`);
        continue;
      }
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
  const seen = new Set<GuiStyleNode>();
  let cursor: GuiStyleNode | null | undefined = node;
  while (cursor && !seen.has(cursor)) {
    seen.add(cursor);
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

/**
 * Resolves a `$Token` attribute reference iteratively through chained tokens
 * with cycle protection.
 */
export interface EffectiveTokensResult {
  tokens: Record<string, StylePropertyValue>;
  resolvedTokens: Record<string, StylePropertyValue>;
  cyclesDetected: string[];
}

/**
 * Computes the effective merged and resolved `$Token` table for a list of StyleSheets
 * across their `StyleDerive` inheritance chain (attributes + tokens, base-first).
 */
export function getEffectiveStyleTokens(
  sheets: StyleSheetNode[],
  options: Pick<ResolveStyleOptions, 'sheetMap'> = {},
): EffectiveTokensResult {
  const sheetMap = toSheetMap(sheets, options.sheetMap);
  const { orderedSheets, cyclesDetected } = collectDerivedSheets(sheets, sheetMap);
  const tokens: Record<string, StylePropertyValue> = {};
  for (const sheet of orderedSheets) {
    if (sheet.attributes) Object.assign(tokens, sheet.attributes);
    if (sheet.tokens) Object.assign(tokens, sheet.tokens);
  }
  const resolvedTokens: Record<string, StylePropertyValue> = {};
  for (const [k, v] of Object.entries(tokens)) {
    resolvedTokens[k] = resolveStyleToken(v, tokens);
  }
  return { tokens, resolvedTokens, cyclesDetected };
}

export function resolveStyleToken(
  value: StylePropertyValue,
  tokens: Record<string, StylePropertyValue>,
): StylePropertyValue {
  let current: StylePropertyValue = value;
  const seen = new Set<string>();
  while (typeof current === 'string' && current.startsWith('$')) {
    const key = current.slice(1).trim();
    if (!key || seen.has(key) || !Object.prototype.hasOwnProperty.call(tokens, key)) {
      break;
    }
    seen.add(key);
    current = tokens[key];
  }
  return current;
}

function combineNestedSelector(parentSelector: string, childSelector: string): string {
  const parentTrimmed = parentSelector.trim();
  const childTrimmed = childSelector.trim();
  if (!parentTrimmed) return childTrimmed;
  const parentSplit = splitSelectorList(parentTrimmed);
  const childSplit = splitSelectorList(childTrimmed);
  if (parentSplit.error || childSplit.error) return childSelector;

  const combined: string[] = [];
  for (const p of parentSplit.parts) {
    for (const c of childSplit.parts) {
      if (c.includes('&')) {
        combined.push(c.replace(/&/g, p));
      } else if (c.startsWith(':') || c.startsWith('.') || c.startsWith('#') || c.startsWith('[')) {
        combined.push(`${p}${c}`);
      } else {
        combined.push(`${p} ${c}`);
      }
    }
  }
  return combined.join(', ');
}

function collectActiveQueryRules(
  queries: StyleQueryNode[] | undefined,
  queryContext: StyleQueryContext | undefined,
  seenQueries: Set<StyleQueryNode>,
  out: StyleRuleNode[],
): void {
  if (!queries || queries.length === 0) return;
  for (const query of queries) {
    if (seenQueries.has(query)) continue;
    seenQueries.add(query);
    const active = queryContext ? evaluateStyleQuery(query, queryContext) : query.isActive;
    if (!active) continue;
    if (query.rules) {
      out.push(...query.rules);
    }
    if (query.queries) {
      collectActiveQueryRules(query.queries, queryContext, seenQueries, out);
    }
  }
}

function flattenStyleRules(
  rules: StyleRuleNode[],
  parentSelector: string | null,
  seenRules: Set<StyleRuleNode>,
  out: Array<{ rule: StyleRuleNode; effectiveSelector: string }>,
): void {
  for (const rule of rules) {
    if (seenRules.has(rule)) continue;
    seenRules.add(rule);
    const effectiveSelector = parentSelector
      ? combineNestedSelector(parentSelector, rule.selector)
      : rule.selector;
    out.push({ rule, effectiveSelector });
    if (rule.rules && rule.rules.length > 0) {
      flattenStyleRules(rule.rules, effectiveSelector, seenRules, out);
    }
  }
}

export interface CompiledStyleRuleEntry {
  rule: StyleRuleNode;
  sheetId: string;
  sheetName: string;
  sheetOrder: number;
  ruleOrder: number;
  selectors: ParsedComplexSelector[];
  resolvedProperties: Array<[string, StylePropertyValue]>;
}

export interface CompiledStyleSheets {
  orderedSheets: StyleSheetNode[];
  visitedSheets: string[];
  cyclesDetected: string[];
  tokens: Record<string, StylePropertyValue>;
  entries: CompiledStyleRuleEntry[];
  byId: Map<string, CompiledStyleRuleEntry[]>;
  byTag: Map<string, CompiledStyleRuleEntry[]>;
  byClass: Map<string, CompiledStyleRuleEntry[]>;
  universal: CompiledStyleRuleEntry[];
}

function indexCompiledEntry(
  entry: CompiledStyleRuleEntry,
  byId: Map<string, CompiledStyleRuleEntry[]>,
  byTag: Map<string, CompiledStyleRuleEntry[]>,
  byClass: Map<string, CompiledStyleRuleEntry[]>,
  universal: CompiledStyleRuleEntry[],
): void {
  const push = (map: Map<string, CompiledStyleRuleEntry[]>, key: string): void => {
    let bucket = map.get(key);
    if (!bucket) {
      bucket = [];
      map.set(key, bucket);
    }
    if (bucket[bucket.length - 1] !== entry) {
      bucket.push(entry);
    }
  };

  for (const sel of entry.selectors) {
    const last = sel.segments[sel.segments.length - 1].compound;
    if (last.id !== null) {
      push(byId, last.id);
    } else if (last.tags.length > 0) {
      push(byTag, last.tags[0]);
    } else if (last.className !== null) {
      push(byClass, last.className);
    } else {
      if (universal[universal.length - 1] !== entry) {
        universal.push(entry);
      }
    }
  }
}

/**
 * Pre-compiles a set of StyleSheets (derivation DAG, merged tokens, active StyleQueries,
 * flattened nested rules, parsed selectors, pre-resolved token values, and inverted
 * id/tag/class rule buckets) for fast multi-node resolution.
 */
export function compileStyleSheets(
  sheets: StyleSheetNode[],
  options: Pick<ResolveStyleOptions, 'sheetMap' | 'queryContext'> = {},
): CompiledStyleSheets {
  const sheetMap = toSheetMap(sheets, options.sheetMap);
  const { orderedSheets, cyclesDetected } = collectDerivedSheets(sheets, sheetMap);

  const tokens: Record<string, StylePropertyValue> = {};
  for (const sheet of orderedSheets) {
    if (sheet.attributes) {
      Object.assign(tokens, sheet.attributes);
    }
    if (sheet.tokens) {
      Object.assign(tokens, sheet.tokens);
    }
  }

  const entries: CompiledStyleRuleEntry[] = [];
  const byId = new Map<string, CompiledStyleRuleEntry[]>();
  const byTag = new Map<string, CompiledStyleRuleEntry[]>();
  const byClass = new Map<string, CompiledStyleRuleEntry[]>();
  const universal: CompiledStyleRuleEntry[] = [];
  let ruleOrder = 0;

  orderedSheets.forEach((sheet, sheetOrder) => {
    const rawRules: StyleRuleNode[] = [...sheet.rules];
    collectActiveQueryRules(sheet.queries, options.queryContext, new Set<StyleQueryNode>(), rawRules);

    const flattened: Array<{ rule: StyleRuleNode; effectiveSelector: string }> = [];
    flattenStyleRules(rawRules, null, new Set<StyleRuleNode>(), flattened);

    for (const { rule, effectiveSelector } of flattened) {
      const parsed = parseSelector(effectiveSelector);
      if (parsed.error || parsed.selectors.length === 0) continue;
      const resolvedProperties: Array<[string, StylePropertyValue]> = [];
      for (const [key, rawVal] of Object.entries(rule.properties)) {
        resolvedProperties.push([key, resolveStyleToken(rawVal, tokens)]);
      }
      const entry: CompiledStyleRuleEntry = {
        rule,
        sheetId: sheet.id,
        sheetName: sheet.name,
        sheetOrder,
        ruleOrder: ruleOrder++,
        selectors: parsed.selectors,
        resolvedProperties,
      };
      entries.push(entry);
      indexCompiledEntry(entry, byId, byTag, byClass, universal);
    }
  });

  return {
    orderedSheets,
    visitedSheets: orderedSheets.map((s) => s.id),
    cyclesDetected,
    tokens,
    entries,
    byId,
    byTag,
    byClass,
    universal,
  };
}

/**
 * Resolves a single GUI node against pre-compiled StyleSheets using inverted
 * id/tag/class buckets and pre-resolved token properties.
 */
export function resolveCompiledGuiStyle(
  compiled: CompiledStyleSheets,
  node: GuiStyleNode,
  activeStates?: Iterable<string>,
  options: Pick<ResolveStyleOptions, 'pseudoInstance' | 'includeNodeProperties'> = {},
): ResolvedGuiStyle {
  const baseStates = activeStates ? normalizeStateSet(activeStates) : EMPTY_STATE_SET;
  const targetStates = getNodeStateSet(node, baseStates);
  const filterPseudo = options.pseudoInstance !== undefined && options.pseudoInstance !== null
    ? options.pseudoInstance
    : undefined;

  interface CandidateRule {
    entry: CompiledStyleRuleEntry;
    specificity: SelectorSpecificity;
    pseudoInstance: string | null;
  }

  const candidates: CandidateRule[] = [];
  const seenOrders = new Set<number>();

  const evalBucket = (bucket: CompiledStyleRuleEntry[] | undefined): void => {
    if (!bucket) return;
    for (let b = 0; b < bucket.length; b += 1) {
      const entry = bucket[b];
      if (seenOrders.has(entry.ruleOrder)) continue;
      seenOrders.add(entry.ruleOrder);

      const sels = entry.selectors;
      if (sels.length === 1) {
        const sel = sels[0];
        const lastIdx = sel.segments.length - 1;
        const target = sel.segments[lastIdx].compound.pseudoInstance;
        if (filterPseudo !== undefined && target !== filterPseudo) continue;
        if (matchComplexFromRight(sel.segments, lastIdx, node, targetStates, true, null)) {
          candidates.push({
            entry,
            specificity: sel.specificity,
            pseudoInstance: target,
          });
        }
        continue;
      }

      // Multi-selector rule: keep highest specificity per pseudoInstance target.
      let singleTarget: string | null | undefined;
      let singleSpec: SelectorSpecificity | null = null;
      let multiMap: Map<string | null, SelectorSpecificity> | null = null;

      for (let s = 0; s < sels.length; s += 1) {
        const sel = sels[s];
        const lastIdx = sel.segments.length - 1;
        const target = sel.segments[lastIdx].compound.pseudoInstance;
        if (filterPseudo !== undefined && target !== filterPseudo) continue;
        if (!matchComplexFromRight(sel.segments, lastIdx, node, targetStates, true, null)) {
          continue;
        }
        if (multiMap) {
          const prev = multiMap.get(target);
          if (!prev || compareSpecificity(sel.specificity, prev) > 0) {
            multiMap.set(target, sel.specificity);
          }
        } else if (singleSpec === null) {
          singleTarget = target;
          singleSpec = sel.specificity;
        } else if (singleTarget === target) {
          if (compareSpecificity(sel.specificity, singleSpec) > 0) {
            singleSpec = sel.specificity;
          }
        } else {
          multiMap = new Map<string | null, SelectorSpecificity>();
          multiMap.set(singleTarget as string | null, singleSpec);
          multiMap.set(target, sel.specificity);
        }
      }

      if (multiMap) {
        for (const [target, specificity] of multiMap.entries()) {
          candidates.push({ entry, specificity, pseudoInstance: target });
        }
      } else if (singleSpec !== null) {
        candidates.push({
          entry,
          specificity: singleSpec,
          pseudoInstance: singleTarget as string | null,
        });
      }
    }
  };

  evalBucket(compiled.universal);
  if (node.name) {
    evalBucket(compiled.byId.get(node.name));
  }
  if (node.tags && node.tags.length > 0) {
    for (let t = 0; t < node.tags.length; t += 1) {
      evalBucket(compiled.byTag.get(node.tags[t]));
    }
  }
  let cls: string | undefined = node.className;
  let depth = 0;
  while (cls && depth < 16) {
    evalBucket(compiled.byClass.get(cls));
    cls = GUI_CLASS_SUPERCLASS[cls];
    depth += 1;
  }

  if (candidates.length > 1) {
    candidates.sort((a, b) => {
      const pa = safeSortNumber(a.entry.rule.priority, 0);
      const pb = safeSortNumber(b.entry.rule.priority, 0);
      if (pa !== pb) return pa - pb;
      const specDiff = compareSpecificity(a.specificity, b.specificity);
      if (specDiff !== 0) return specDiff;
      if (a.entry.sheetOrder !== b.entry.sheetOrder) {
        return a.entry.sheetOrder - b.entry.sheetOrder;
      }
      const ia = safeSortNumber(a.entry.rule.index, -1);
      const ib = safeSortNumber(b.entry.rule.index, -1);
      if (ia !== ib) return ia - ib;
      return a.entry.ruleOrder - b.entry.ruleOrder;
    });
  }

  const properties: Record<string, StylePropertyValue> = {};
  const pseudoInstances: Record<string, Record<string, StylePropertyValue>> = {};
  const transitions: Record<string, unknown> = {};
  const pseudoTransitions: Record<string, Record<string, unknown>> = {};
  let hasTransitions = false;
  let hasPseudoTransitions = false;

  for (let c = 0; c < candidates.length; c += 1) {
    const cand = candidates[c];
    const targetMap = cand.pseudoInstance
      ? (pseudoInstances[cand.pseudoInstance] ??= {})
      : properties;
    const props = cand.entry.resolvedProperties;
    for (let p = 0; p < props.length; p += 1) {
      targetMap[props[p][0]] = props[p][1];
    }
    if (cand.entry.rule.propertyTransitions) {
      if (cand.pseudoInstance) {
        const pTrans = (pseudoTransitions[cand.pseudoInstance] ??= {});
        for (const [tKey, tVal] of Object.entries(cand.entry.rule.propertyTransitions)) {
          pTrans[tKey] = tVal;
          hasPseudoTransitions = true;
        }
      } else {
        for (const [tKey, tVal] of Object.entries(cand.entry.rule.propertyTransitions)) {
          transitions[tKey] = tVal;
          hasTransitions = true;
        }
      }
    }
  }

  if (options.includeNodeProperties) {
    if (node.properties) {
      for (const [key, rawVal] of Object.entries(node.properties)) {
        properties[key] = resolveStyleToken(rawVal, compiled.tokens);
      }
    }
    if (node.pseudoInstances) {
      for (const [pseudoKey, pseudoProps] of Object.entries(node.pseudoInstances)) {
        const targetMap = (pseudoInstances[pseudoKey] ??= {});
        for (const [k, rawVal] of Object.entries(pseudoProps)) {
          targetMap[k] = resolveStyleToken(rawVal, compiled.tokens);
        }
      }
    }
  }

  return {
    properties,
    pseudoInstances,
    ...(hasTransitions ? { transitions } : {}),
    ...(hasPseudoTransitions ? { pseudoTransitions } : {}),
    matchedRules: candidates.map((c) => ({
      rule: c.entry.rule,
      sheetId: c.entry.sheetId,
      sheetName: c.entry.sheetName,
      specificity: c.specificity,
      pseudoInstance: c.pseudoInstance,
    })),
    visitedSheets: compiled.visitedSheets,
    cyclesDetected: compiled.cyclesDetected,
  };
}

export function updateStyleQueryStates(
  sheet: StyleSheetNode,
  context: StyleQueryContext = {},
): string[] {
  const activeIds: string[] = [];
  const seen = new Set<StyleQueryNode>();

  function walk(queries: StyleQueryNode[] | undefined, parentActive: boolean): void {
    if (!queries) return;
    for (const q of queries) {
      if (seen.has(q)) continue;
      seen.add(q);
      const isActive = parentActive && evaluateStyleQuery(q, context);
      q.isActive = isActive;
      if (isActive) activeIds.push(q.id);
      if (q.queries) walk(q.queries, isActive);
    }
  }

  walk(sheet.queries, true);
  return activeIds;
}

export function resolveGuiSubtreeStyles(
  nodes: GuiStyleNode[],
  sheets: StyleSheetNode[],
  options: ResolveStyleOptions & { activeStatesByNode?: Map<GuiStyleNode, Iterable<string>> } = {},
): Map<GuiStyleNode, ResolvedGuiStyle> {
  const sheetMap = toSheetMap(sheets, options.sheetMap);
  const baseCompiled = compileStyleSheets(sheets, {
    sheetMap,
    queryContext: options.queryContext,
  });
  const linkedCache = new Map<string, CompiledStyleSheets>();
  const results = new Map<GuiStyleNode, ResolvedGuiStyle>();

  for (const node of nodes) {
    const linked = collectLinkedSheets(node, sheetMap);
    let compiled = baseCompiled;
    if (linked.length > 0) {
      const cacheKey = linked.map((s) => s.id).join('\u0000');
      let cached = linkedCache.get(cacheKey);
      if (!cached) {
        cached = compileStyleSheets([...linked, ...sheets], {
          sheetMap,
          queryContext: options.queryContext,
        });
        linkedCache.set(cacheKey, cached);
      }
      compiled = cached;
    }
    const states = options.activeStatesByNode?.get(node);
    results.set(node, resolveCompiledGuiStyle(compiled, node, states, options));
  }

  return results;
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
  const compiled = compileStyleSheets(rootSheets, {
    sheetMap,
    queryContext: options.queryContext,
  });
  return resolveCompiledGuiStyle(compiled, node, activeStates, options);
}

function safePadValue(v: number | undefined): number {
  return typeof v === 'number' && Number.isFinite(v) ? Math.max(0, v) : 0;
}

function normalizePadding(padding?: number | Partial<FlexPadding>): FlexPadding {
  if (typeof padding === 'number') {
    const p = safePadValue(padding);
    return { top: p, right: p, bottom: p, left: p };
  }
  return {
    top: safePadValue(padding?.top),
    right: safePadValue(padding?.right),
    bottom: safePadValue(padding?.bottom),
    left: safePadValue(padding?.left),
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
  const flexAlignment = options.flexAlignment ?? 'None';
  const isHorizontal = fillDirection === 'Horizontal';

  const safeWidth = Number.isFinite(containerSize.width) ? containerSize.width : 0;
  const safeHeight = Number.isFinite(containerSize.height) ? containerSize.height : 0;
  const innerWidth = Math.max(0, safeWidth - pad.left - pad.right);
  const innerHeight = Math.max(0, safeHeight - pad.top - pad.bottom);
  const mainContainer = isHorizontal ? innerWidth : innerHeight;
  const crossContainer = isHorizontal ? innerHeight : innerWidth;
  const safeGap = Number.isFinite(gap) ? Math.max(0, gap) : 0;
  const totalGap = items.length > 1 ? safeGap * (items.length - 1) : 0;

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
    minCross: number;
    maxCross: number;
    main: number;
    frozen: boolean;
  }

  const work: WorkItem[] = items.map((input, index) => {
    const flex = createUIFlexItem(input.flex);
    const { grow, shrink } = effectiveFlexRatios(flex);
    const rawBaseMain = isHorizontal ? input.baseSize.width : input.baseSize.height;
    const rawBaseCross = isHorizontal ? input.baseSize.height : input.baseSize.width;
    const baseMain = Number.isFinite(rawBaseMain) ? Math.max(0, rawBaseMain) : 0;
    const baseCross = Number.isFinite(rawBaseCross) ? Math.max(0, rawBaseCross) : 0;
    const rawMin = isHorizontal ? (input.minSize?.width ?? 0) : (input.minSize?.height ?? 0);
    const minMain = Number.isFinite(rawMin) ? Math.max(0, rawMin) : 0;
    const rawMax = isHorizontal
      ? (input.maxSize?.width ?? Number.POSITIVE_INFINITY)
      : (input.maxSize?.height ?? Number.POSITIVE_INFINITY);
    const maxMain = Number.isNaN(rawMax) ? Number.POSITIVE_INFINITY : Math.max(minMain, rawMax);
    const rawMinCross = isHorizontal ? (input.minSize?.height ?? 0) : (input.minSize?.width ?? 0);
    const minCross = Number.isFinite(rawMinCross) ? Math.max(0, rawMinCross) : 0;
    const rawMaxCross = isHorizontal
      ? (input.maxSize?.height ?? Number.POSITIVE_INFINITY)
      : (input.maxSize?.width ?? Number.POSITIVE_INFINITY);
    const maxCross = Number.isNaN(rawMaxCross)
      ? Number.POSITIVE_INFINITY
      : Math.max(minCross, rawMaxCross);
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
      minCross,
      maxCross,
      main: Math.min(maxMain, Math.max(minMain, baseMain)),
      frozen: false,
    };
  });

  if (flexAlignment === 'Fill') {
    for (const w of work) {
      if (w.flex.flexMode === 'None') {
        w.grow = 1;
        w.shrink = 1;
      }
    }
  }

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

  const itemsMainSum = work.reduce((acc, w) => acc + w.main, 0);
  const leftoverMain = Math.max(0, mainContainer - itemsMainSum - totalGap);
  let leadingOffset = 0;
  let effectiveGap = safeGap;

  if (leftoverMain > 0 && work.length > 0) {
    if (flexAlignment === 'SpaceBetween' && work.length > 1) {
      effectiveGap = safeGap + leftoverMain / (work.length - 1);
    } else if (flexAlignment === 'SpaceAround') {
      const slot = leftoverMain / work.length;
      leadingOffset = slot / 2;
      effectiveGap = safeGap + slot;
    } else if (flexAlignment === 'SpaceEvenly') {
      const slot = leftoverMain / (work.length + 1);
      leadingOffset = slot;
      effectiveGap = safeGap + slot;
    }
  }

  let cursor = (isHorizontal ? pad.left : pad.top) + leadingOffset;
  const crossStart = isHorizontal ? pad.top : pad.left;
  let usedCross = 0;

  const layoutItems: FlexLayoutItemResult[] = work.map((w) => {
    const resolvedAlign: ItemLineAlignment =
      w.flex.itemLineAlignment === 'Automatic' ? defaultAlign : w.flex.itemLineAlignment;

    let cross = Math.min(w.maxCross, Math.max(w.minCross, w.baseCross));
    let crossOffset = 0;
    if (resolvedAlign === 'Stretch') {
      cross = Math.min(w.maxCross, Math.max(w.minCross, crossContainer));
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

    cursor += w.main + effectiveGap;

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

function toByte(channel: number, isUnitSpace: boolean): number {
  if (!Number.isFinite(channel)) return 0;
  const scaled = isUnitSpace ? channel * 255 : channel;
  return Math.max(0, Math.min(255, Math.round(scaled)));
}

function formatFontWeight(weight: unknown): string | null {
  if (typeof weight === 'number' && Number.isFinite(weight)) {
    return String(Math.max(100, Math.min(900, Math.round(weight))));
  }
  if (typeof weight === 'string') {
    const map: Record<string, string> = {
      thin: '100',
      extralight: '200',
      light: '300',
      regular: '400',
      medium: '500',
      semibold: '600',
      bold: '700',
      extrabold: '800',
      heavy: '900',
    };
    const key = weight.replace(/^Enum\.FontWeight\./i, '').toLowerCase();
    return map[key] ?? null;
  }
  return null;
}

function parseHexColor(hex: string): Color3Value | null {
  const m3 = /^#([0-9a-fA-F]{3})$/.exec(hex.trim());
  if (m3) {
    const s = m3[1];
    return {
      r: parseInt(s[0] + s[0], 16),
      g: parseInt(s[1] + s[1], 16),
      b: parseInt(s[2] + s[2], 16),
    };
  }
  const m6 = /^#([0-9a-fA-F]{6})$/.exec(hex.trim());
  if (m6) {
    const s = m6[1];
    return {
      r: parseInt(s.slice(0, 2), 16),
      g: parseInt(s.slice(2, 4), 16),
      b: parseInt(s.slice(4, 6), 16),
    };
  }
  return null;
}

function formatColor(color: Color3Value, transparency?: number): string {
  const isUnitSpace =
    (!Number.isFinite(color.r) || color.r <= 1) &&
    (!Number.isFinite(color.g) || color.g <= 1) &&
    (!Number.isFinite(color.b) || color.b <= 1);
  const r = toByte(color.r, isUnitSpace);
  const g = toByte(color.g, isUnitSpace);
  const b = toByte(color.b, isUnitSpace);
  if (typeof transparency === 'number' && Number.isFinite(transparency) && transparency > 0) {
    const a = Math.max(0, Math.min(1, 1 - transparency));
    return `rgba(${r}, ${g}, ${b}, ${Number(a.toFixed(3))})`;
  }
  return `rgb(${r}, ${g}, ${b})`;
}

function formatColorString(value: string, transparency?: number): string {
  if (typeof transparency === 'number' && transparency > 0) {
    const parsed = parseHexColor(value);
    if (parsed) {
      return formatColor(parsed, transparency);
    }
  }
  return value;
}

function formatUDim(u: UDimValue): string {
  const scale = Number.isFinite(u.scale) ? (Object.is(u.scale, -0) ? 0 : u.scale) : 0;
  const offset = Number.isFinite(u.offset) ? (Object.is(u.offset, -0) ? 0 : u.offset) : 0;
  if (scale === 0) return `${offset}px`;
  if (offset === 0) return `${Number((scale * 100).toFixed(4))}%`;
  const sign = offset >= 0 ? '+' : '-';
  return `calc(${Number((scale * 100).toFixed(4))}% ${sign} ${Math.abs(offset)}px)`;
}

export function toCssDeclarations(props: Record<string, StylePropertyValue>): string {
  const decls: string[] = [];
  const transforms: string[] = [];
  const bgTransparency =
    typeof props.BackgroundTransparency === 'number' ? props.BackgroundTransparency : undefined;
  const textTransparency =
    typeof props.TextTransparency === 'number' ? props.TextTransparency : undefined;
  const textStrokeTransparency =
    typeof props.TextStrokeTransparency === 'number' ? props.TextStrokeTransparency : undefined;

  for (const [key, value] of Object.entries(props)) {
    if (value === undefined || value === null) continue;

    switch (key) {
      case 'BackgroundColor3':
        if (isColor3(value)) {
          decls.push(`background-color: ${formatColor(value, bgTransparency)}`);
        } else if (typeof value === 'string') {
          decls.push(`background-color: ${formatColorString(value, bgTransparency)}`);
        }
        break;
      case 'BackgroundTransparency':
        if (!('BackgroundColor3' in props) && typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`--rbx-background-transparency: ${value}`);
        }
        break;
      case 'TextColor3':
        if (isColor3(value)) {
          decls.push(`color: ${formatColor(value, textTransparency)}`);
        } else if (typeof value === 'string') {
          decls.push(`color: ${formatColorString(value, textTransparency)}`);
        }
        break;
      case 'TextTransparency':
        if (!('TextColor3' in props) && typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`--rbx-text-transparency: ${value}`);
        }
        break;
      case 'TextSize':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`font-size: ${value}px`);
        }
        break;
      case 'TextXAlignment':
        if (value === 'Left' || value === 'Center' || value === 'Right') {
          decls.push(`text-align: ${value.toLowerCase()}`);
        }
        break;
      case 'TextYAlignment':
        if (value === 'Top') decls.push('align-items: flex-start');
        else if (value === 'Center') decls.push('align-items: center');
        else if (value === 'Bottom') decls.push('align-items: flex-end');
        break;
      case 'TextWrapped':
        if (typeof value === 'boolean') {
          decls.push(value ? 'white-space: normal; word-wrap: break-word' : 'white-space: nowrap');
        }
        break;
      case 'TextTruncate':
        if (value === 'AtEnd' || value === 'SplitWord') {
          decls.push('text-overflow: ellipsis; overflow: hidden');
        }
        break;
      case 'Font':
      case 'FontFace':
        if (typeof value === 'string' && value.length > 0) {
          decls.push(`font-family: ${value}`);
        } else if (typeof value === 'object' && value !== null) {
          const ff = value as Record<string, unknown>;
          if (typeof ff.Family === 'string' && ff.Family.length > 0) {
            const cleaned = ff.Family.replace(/^rbxasset:\/\/fonts\/families\//i, '').replace(/\.json$/i, '');
            decls.push(`font-family: ${cleaned}`);
          }
          const w = formatFontWeight(ff.Weight);
          if (w) decls.push(`font-weight: ${w}`);
          if (typeof ff.Style === 'string' && ff.Style.toLowerCase().includes('italic')) {
            decls.push('font-style: italic');
          }
        }
        break;
      case 'Interactable':
      case 'Active':
        if (value === false) {
          decls.push('pointer-events: none');
        }
        break;
      case 'ImageColor3':
        if (isColor3(value)) {
          decls.push(`--rbx-image-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`--rbx-image-color: ${value}`);
        }
        break;
      case 'ImageTransparency':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`--rbx-image-transparency: ${value}`);
        }
        break;
      case 'RichText':
        if (typeof value === 'boolean') {
          decls.push(`--rbx-rich-text: ${value ? 1 : 0}`);
        }
        break;
      case 'TextScaled':
        if (value === true) {
          decls.push('--rbx-text-scaled: 1');
        }
        break;
      case 'LineHeight':
        if (typeof value === 'number' && Number.isFinite(value) && value > 0) {
          decls.push(`line-height: ${value}`);
        }
        break;
      case 'FillDirection':
        if (value === 'Horizontal') {
          decls.push('display: flex');
          decls.push('flex-direction: row');
        } else if (value === 'Vertical') {
          decls.push('display: flex');
          decls.push('flex-direction: column');
        }
        break;
      case 'HorizontalAlignment':
        if (value === 'Left') decls.push('justify-content: flex-start');
        else if (value === 'Center') decls.push('justify-content: center');
        else if (value === 'Right') decls.push('justify-content: flex-end');
        break;
      case 'VerticalAlignment':
        if (value === 'Top') decls.push('align-items: flex-start');
        else if (value === 'Center') decls.push('align-items: center');
        else if (value === 'Bottom') decls.push('align-items: flex-end');
        break;
      case 'Wraps':
        if (typeof value === 'boolean') {
          decls.push(`flex-wrap: ${value ? 'wrap' : 'nowrap'}`);
        }
        break;
      case 'ItemLineAlignment':
        if (value === 'Start') decls.push('align-self: flex-start');
        else if (value === 'Center') decls.push('align-self: center');
        else if (value === 'End') decls.push('align-self: flex-end');
        else if (value === 'Stretch') decls.push('align-self: stretch');
        break;
      case 'HorizontalFlex':
      case 'VerticalFlex':
        if (value === 'SpaceBetween') decls.push('justify-content: space-between');
        else if (value === 'SpaceAround') decls.push('justify-content: space-around');
        else if (value === 'SpaceEvenly') decls.push('justify-content: space-evenly');
        else if (value === 'Fill') decls.push('justify-content: stretch');
        break;
      case 'FillDirectionMaxCells':
        if (typeof value === 'number' && Number.isFinite(value) && value >= 0) {
          decls.push(`--rbx-max-cells: ${Math.floor(value)}`);
        }
        break;
      case 'StartCorner':
        if (typeof value === 'string' && value.length > 0) {
          decls.push(`--rbx-start-corner: ${value}`);
        }
        break;
      case 'PlaceholderColor3':
        if (isColor3(value)) {
          decls.push(`--rbx-placeholder-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`--rbx-placeholder-color: ${value}`);
        }
        break;
      case 'SelectionOrder':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`--rbx-selection-order: ${Math.floor(value)}`);
        }
        break;
      case 'FlexMode':
        if (value === 'Grow') decls.push('flex: 1 0 auto');
        else if (value === 'Shrink') decls.push('flex: 0 1 auto');
        else if (value === 'Fill') decls.push('flex: 1 1 auto');
        else if (value === 'None') decls.push('flex: 0 0 auto');
        break;
      case 'CellSize':
        if (isUDim2(value)) {
          decls.push(`--rbx-cell-width: ${formatUDim(value.x)}`);
          decls.push(`--rbx-cell-height: ${formatUDim(value.y)}`);
        }
        break;
      case 'CellPadding':
        if (isUDim2(value)) {
          decls.push(`column-gap: ${formatUDim(value.x)}`);
          decls.push(`row-gap: ${formatUDim(value.y)}`);
        }
        break;
      case 'ScrollBarThickness':
        if (typeof value === 'number' && Number.isFinite(value) && value >= 0) {
          decls.push(`--rbx-scrollbar-thickness: ${value}px`);
        }
        break;
      case 'CanvasSize':
        if (isUDim2(value)) {
          decls.push(`--rbx-canvas-width: ${formatUDim(value.x)}`);
          decls.push(`--rbx-canvas-height: ${formatUDim(value.y)}`);
        }
        break;
      case 'GroupTransparency':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`opacity: ${Number(Math.max(0, Math.min(1, 1 - value)).toFixed(3))}`);
        }
        break;
      case 'GroupColor3':
        if (isColor3(value)) {
          decls.push(`--rbx-group-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`--rbx-group-color: ${value}`);
        }
        break;
      case 'TextStrokeColor3':
        if (textStrokeTransparency === undefined || textStrokeTransparency < 1) {
          if (isColor3(value)) {
            decls.push(`-webkit-text-stroke: 1px ${formatColor(value, textStrokeTransparency)}`);
          } else if (typeof value === 'string') {
            decls.push(`-webkit-text-stroke: 1px ${formatColorString(value, textStrokeTransparency)}`);
          }
        }
        break;
      case 'BorderMode':
        if (value === 'Inset') decls.push('box-sizing: border-box');
        else if (value === 'Outline') decls.push('outline-style: solid');
        break;
      case 'AspectRatio':
        if (typeof value === 'number' && Number.isFinite(value) && value > 0) {
          decls.push(`aspect-ratio: ${value}`);
        }
        break;
      case 'MinSize':
        if (isVector2(value)) {
          if (Number.isFinite(value.x) && value.x > 0) decls.push(`min-width: ${value.x}px`);
          if (Number.isFinite(value.y) && value.y > 0) decls.push(`min-height: ${value.y}px`);
        }
        break;
      case 'MaxSize':
        if (isVector2(value)) {
          if (Number.isFinite(value.x)) decls.push(`max-width: ${value.x}px`);
          if (Number.isFinite(value.y)) decls.push(`max-height: ${value.y}px`);
        }
        break;
      case 'Padding':
        if (isUDim(value)) decls.push(`gap: ${formatUDim(value)}`);
        else if (typeof value === 'number' && Number.isFinite(value)) decls.push(`gap: ${value}px`);
        break;
      case 'BorderColor3':
        if (isColor3(value)) {
          decls.push(`border-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`border-color: ${value}`);
        }
        break;
      case 'BorderSizePixel':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`border-width: ${value}px`);
          if (value > 0) decls.push('border-style: solid');
        }
        break;
      case 'Color':
        if (isColor3(value)) {
          decls.push(`border-color: ${formatColor(value)}`);
        } else if (typeof value === 'string') {
          decls.push(`border-color: ${value}`);
        } else if (Array.isArray(value) && value.length >= 2) {
          const stops: string[] = [];
          for (const item of value) {
            if (typeof item !== 'object' || item === null) continue;
            const kp = item as Record<string, unknown>;
            const t = typeof kp.time === 'number' && Number.isFinite(kp.time)
              ? Math.max(0, Math.min(1, kp.time))
              : undefined;
            const c = kp.color ?? kp.value;
            const colorStr =
              c && isColor3(c as StylePropertyValue)
                ? formatColor(c as Color3Value)
                : typeof c === 'string'
                  ? c
                  : null;
            if (colorStr) {
              stops.push(t !== undefined ? `${colorStr} ${Number((t * 100).toFixed(2))}%` : colorStr);
            }
          }
          if (stops.length >= 2) {
            const rot = typeof props.Rotation === 'number' && Number.isFinite(props.Rotation)
              ? props.Rotation + 90
              : 90;
            decls.push(`background-image: linear-gradient(${rot}deg, ${stops.join(', ')})`);
          }
        }
        break;
      case 'LineJoinMode':
        if (typeof value === 'string' && value.length > 0) {
          decls.push(`--rbx-stroke-line-join: ${value.toLowerCase()}`);
        }
        break;
      case 'ApplyStrokeMode':
        if (typeof value === 'string' && value.length > 0) {
          decls.push(`--rbx-stroke-apply-mode: ${value.toLowerCase()}`);
        }
        break;
      case 'Thickness':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`border-width: ${value}px`);
          if (value > 0) decls.push('border-style: solid');
        }
        break;
      case 'Transparency':
        if (typeof value === 'number' && Number.isFinite(value)) {
          decls.push(`opacity: ${Number(Math.max(0, Math.min(1, 1 - value)).toFixed(3))}`);
        }
        break;
      case 'CornerRadius':
        if (isUDim(value)) {
          decls.push(`border-radius: ${formatUDim(value)}`);
        } else if (typeof value === 'number' && Number.isFinite(value)) {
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
        else if (typeof value === 'number' && Number.isFinite(value)) decls.push(`padding-top: ${value}px`);
        break;
      case 'PaddingRight':
        if (isUDim(value)) decls.push(`padding-right: ${formatUDim(value)}`);
        else if (typeof value === 'number' && Number.isFinite(value)) decls.push(`padding-right: ${value}px`);
        break;
      case 'PaddingBottom':
        if (isUDim(value)) decls.push(`padding-bottom: ${formatUDim(value)}`);
        else if (typeof value === 'number' && Number.isFinite(value)) decls.push(`padding-bottom: ${value}px`);
        break;
      case 'PaddingLeft':
        if (isUDim(value)) decls.push(`padding-left: ${formatUDim(value)}`);
        else if (typeof value === 'number' && Number.isFinite(value)) decls.push(`padding-left: ${value}px`);
        break;
      case 'Visible':
        if (value === false) decls.push('display: none');
        break;
      case 'ZIndex':
        if (typeof value === 'number' && Number.isFinite(value)) decls.push(`z-index: ${value}`);
        break;
      case 'Rotation':
        if (typeof value === 'number' && Number.isFinite(value)) {
          transforms.push(`rotate(${value}deg)`);
        }
        break;
      case 'Scale':
        if (typeof value === 'number' && Number.isFinite(value)) {
          transforms.push(`scale(${value})`);
        }
        break;
      case 'LayoutOrder':
        if (typeof value === 'number' && Number.isFinite(value)) decls.push(`order: ${value}`);
        break;
      case 'AnchorPoint':
        if (isVector2(value) && Number.isFinite(value.x) && Number.isFinite(value.y)) {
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

  if (transforms.length > 0) {
    decls.push(`transform: ${transforms.join(' ')}`);
  }

  return decls.join('; ');
}

function formatCssTokenValue(val: StylePropertyValue): string | null {
  if (val === null || val === undefined) return null;
  if (typeof val === 'string') return val;
  if (typeof val === 'number') return Number.isFinite(val) ? String(val) : null;
  if (typeof val === 'boolean') return String(val);
  if (isColor3(val)) return formatColor(val);
  if (isUDim(val)) return formatUDim(val);
  return null;
}

/**
 * Exports a compiled list of Roblox StyleSheets into a readable CSS stylesheet
 * (CSS custom properties for `$Tokens` + rule blocks with resolved declarations).
 */
export function styleSheetToCss(
  sheets: StyleSheetNode[],
  options: Pick<ResolveStyleOptions, 'sheetMap' | 'queryContext'> = {},
): string {
  const compiled = compileStyleSheets(sheets, options);
  const blocks: string[] = [];

  const tokenLines: string[] = [];
  for (const [k, raw] of Object.entries(compiled.tokens)) {
    const resolved = resolveStyleToken(raw, compiled.tokens);
    const formatted = formatCssTokenValue(resolved);
    if (formatted !== null) {
      tokenLines.push(`  --rbx-token-${k}: ${formatted};`);
    }
  }
  if (tokenLines.length > 0) {
    blocks.push(`:root {\n${tokenLines.join('\n')}\n}`);
  }

  for (const entry of compiled.entries) {
    const resolvedMap: Record<string, StylePropertyValue> = {};
    for (const [k, v] of entry.resolvedProperties) {
      resolvedMap[k] = v;
    }
    const decls = toCssDeclarations(resolvedMap);
    if (!decls) continue;
    const selectorText = formatSelector(
      { selectors: entry.selectors, error: '' },
      { descendantCombinator: ' ' },
    );
    blocks.push(`${selectorText} {\n  ${decls.split('; ').join(';\n  ')};\n}`);
  }

  return blocks.join('\n\n');
}

export interface StyleDiffResult {
  changed: Record<string, StylePropertyValue>;
  removed: string[];
  hasChanges: boolean;
}

function styleValuesEqual(a: StylePropertyValue | undefined, b: StylePropertyValue | undefined): boolean {
  if (a === b) return true;
  if (a === null || b === null || typeof a !== 'object' || typeof b !== 'object') {
    return typeof a === 'number' && typeof b === 'number' && Number.isNaN(a) && Number.isNaN(b);
  }
  if (Array.isArray(a) || Array.isArray(b)) {
    if (!Array.isArray(a) || !Array.isArray(b) || a.length !== b.length) return false;
    for (let i = 0; i < a.length; i += 1) {
      if (!styleValuesEqual(a[i] as StylePropertyValue, b[i] as StylePropertyValue)) return false;
    }
    return true;
  }
  const ka = Object.keys(a);
  const kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  for (const k of ka) {
    if (!Object.prototype.hasOwnProperty.call(b, k)) return false;
    if (
      !styleValuesEqual(
        (a as Record<string, StylePropertyValue>)[k],
        (b as Record<string, StylePropertyValue>)[k],
      )
    ) {
      return false;
    }
  }
  return true;
}

/**
 * Computes the minimal property delta between two resolved property maps
 * for incremental Play-Test UI updates on `:Hover` / `:Pressed` / attribute changes.
 */
export function diffResolvedStyles(
  prev: Record<string, StylePropertyValue>,
  next: Record<string, StylePropertyValue>,
): StyleDiffResult {
  const changed: Record<string, StylePropertyValue> = {};
  const removed: string[] = [];

  for (const [k, nextVal] of Object.entries(next)) {
    if (!Object.prototype.hasOwnProperty.call(prev, k) || !styleValuesEqual(prev[k], nextVal)) {
      changed[k] = nextVal;
    }
  }
  for (const k of Object.keys(prev)) {
    if (!Object.prototype.hasOwnProperty.call(next, k)) {
      removed.push(k);
    }
  }

  return {
    changed,
    removed,
    hasChanges: removed.length > 0 || Object.keys(changed).length > 0,
  };
}

export interface ResolvedGuiStyleDiff {
  properties: StyleDiffResult;
  pseudoInstances: Record<string, StyleDiffResult>;
  removedPseudoInstances: string[];
  hasChanges: boolean;
}

/**
 * Computes the incremental property and pseudo-instance delta between two
 * `ResolvedGuiStyle` snapshots for live Play-Test UI patching.
 */
export function diffResolvedGuiStyles(
  prev: ResolvedGuiStyle,
  next: ResolvedGuiStyle,
): ResolvedGuiStyleDiff {
  const properties = diffResolvedStyles(prev.properties, next.properties);
  const pseudoInstances: Record<string, StyleDiffResult> = {};
  const removedPseudoInstances: string[] = [];
  let hasChanges = properties.hasChanges;

  for (const [pseudoKey, nextProps] of Object.entries(next.pseudoInstances)) {
    const prevProps = prev.pseudoInstances[pseudoKey] ?? {};
    const delta = diffResolvedStyles(prevProps, nextProps);
    if (delta.hasChanges) {
      pseudoInstances[pseudoKey] = delta;
      hasChanges = true;
    }
  }
  for (const pseudoKey of Object.keys(prev.pseudoInstances)) {
    if (!Object.prototype.hasOwnProperty.call(next.pseudoInstances, pseudoKey)) {
      removedPseudoInstances.push(pseudoKey);
      hasChanges = true;
    }
  }

  return {
    properties,
    pseudoInstances,
    removedPseudoInstances,
    hasChanges,
  };
}
