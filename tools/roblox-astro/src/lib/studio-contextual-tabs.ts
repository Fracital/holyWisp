/* Roblox Studio 0.751 Declarative Contextual Ribbon Tabs Registry & Parity Helper
 * Grounded in Roblox Studio 0.751 NextGen Ribbon contextual tabs and
 * docs/studio-0578-ida-ui-spec.json (`ribbon.contextualTabs`).
 *
 * Browser-safe, zero-dependency, side-effect-free at import time.
 * Defines the contextual tabs (`UI`, `scriptMenu`, `diffMenu`, `terrainMenu`,
 * `animationMenu`, `avatarMenu`, `physicsMenu`), their typed action descriptors
 * synced with `studio-runtime.ts`, `studio-ribbon.ts`, and `studio-nextgen-icons.ts`,
 * pure activation predicates, and a spec-delta helper.
 */

export type StudioContextualTabId =
  | 'UI'
  | 'scriptMenu'
  | 'diffMenu'
  | 'terrainMenu'
  | 'animationMenu'
  | 'avatarMenu'
  | 'physicsMenu';

/** Canonical ordered list of all Studio 0.751 contextual ribbon tab IDs. */
export const STUDIO_CONTEXTUAL_TAB_IDS: readonly StudioContextualTabId[] = [
  'UI',
  'scriptMenu',
  'diffMenu',
  'terrainMenu',
  'animationMenu',
  'avatarMenu',
  'physicsMenu',
];

export type StudioContextualTabActionStatus = 'WORKING' | 'CAPABILITY-GATED';

export type StudioContextualTabButtonSize = 'large' | 'small';

export type StudioContextualTabActiveKey =
  | 'uiVisible'
  | 'uiGrid'
  | 'deviceEmulator'
  | 'playerEmulator'
  | 'styleEditor'
  | 'alignTool'
  | 'wordWrap'
  | 'showWhitespace'
  | 'scriptAnalysis'
  | 'breakpoints'
  | 'callStack'
  | 'watch'
  | 'remoteDebugger'
  | 'scriptPerformance'
  | 'scriptRecovery'
  | 'codeSnippets'
  | 'diffSideBySide'
  | 'diffIgnoreWhitespace'
  | 'diffWordWrap'
  | 'terrainEditor'
  | 'materialManager'
  | 'globalWind'
  | 'show3DGrid'
  | 'gridMaterial'
  | 'wireframe'
  | 'animationEditor'
  | 'avatarSetup'
  | 'layeredClothing'
  | 'r15Migrator'
  | 'showConstraintDetails'
  | 'showWelds'
  | 'constraintDrawOnTop'
  | 'boundingBoxes'
  | 'collisions'
  | 'joinSurfaces'
  | 'physicsStats'
  | 'anchored';

export interface StudioContextualTabRuntimeState {
  /** Toggle/feature active flags keyed by `StudioContextualTabActiveKey`. */
  toggles?: Partial<Record<StudioContextualTabActiveKey, boolean>>;
  /** Open dock/panel visibility flags keyed by `viewId` from `studio-views.ts`. */
  docks?: Record<string, boolean | undefined>;
  /** Current playtest simulation state. */
  playState?: 'stopped' | 'playing' | 'paused';
  /** Number of currently selected Instances in the Explorer/Viewport. */
  selectionCount?: number;
  /** True when a ScriptEditor document tab is currently active. */
  hasActiveScript?: boolean;
  /** True when a Script diff view is currently active. */
  diffMode?: boolean;
  /** Enabled backend capabilities that can unlock `CAPABILITY-GATED` actions. */
  capabilities?: ReadonlySet<string> | readonly string[];
}

export interface StudioContextualTabAction {
  /** Canonical action identifier for the contextual tab item. */
  id: string;
  /** Human-readable label shown on the ribbon button. */
  label: string;
  /** Keyboard shortcut when bound, or `null` when unbound. */
  shortcut: string | null;
  /** Short description of the action's effect. */
  description: string;
  /** Implementation status: either ready (`WORKING`) or gated on a backend (`CAPABILITY-GATED`). */
  status: StudioContextualTabActionStatus;
  /** Optional NextGen ribbon button size (`large` or `small`). */
  size?: StudioContextualTabButtonSize;
  /** Optional icon key matching `studio-nextgen-icons.ts` (`RIBBON_ICON_MAP`). */
  iconKey?: string;
  /** Optional view ID in `studio-views.ts` when this action opens a dock or view. */
  viewId?: string;
  /** Optional Studio UI / runtime command ID registered in `studio-runtime.ts`. */
  uiActionId?: string;
  /** Optional arguments forwarded to `studio-runtime.ts` when dispatching `uiActionId`. */
  commandArgs?: Record<string, unknown>;
  /** Optional runtime toggle/dock key indicating when this button renders pressed/active. */
  activeStateKey?: StudioContextualTabActiveKey;
  /** True when this action requires a paused playtest simulation (e.g. debugger stepping). */
  requiresPausedSim?: boolean;
  /** True when this action requires a running (non-paused) playtest simulation. */
  requiresRunningSim?: boolean;
  /** True when this action requires an active playtest simulation (playing or paused). */
  requiresActiveSim?: boolean;
  /** True when this action requires an open ScriptEditor document. */
  requiresActiveScript?: boolean;
  /** True when this action requires an active Script diff comparison view. */
  requiresDiffMode?: boolean;
  /** Optional minimum number of selected Instances required to enable this action. */
  minSelectionCount?: number;
  /** Required engine or backend capability when `status` is `'CAPABILITY-GATED'`. */
  requiredCapability?: string;
  /** Human-readable reason when `status` is `'CAPABILITY-GATED'`. */
  gatedReason?: string;
}

export interface StudioContextualTabGroup {
  /** Stable group key within the contextual tab. */
  id: string;
  /** Human-readable group caption displayed below the controls. */
  label: string;
  /** Ordered list of typed action descriptors belonging to this group. */
  actions: readonly StudioContextualTabAction[];
}

export interface StudioContextualTabDef {
  /** Contextual tab id (includes 0.578 spec IDs `UI`, `scriptMenu`, `diffMenu` + 0.751 contextual tabs). */
  id: StudioContextualTabId;
  /** Display label shown on the contextual ribbon tab header. */
  label: string;
  /** Studio 0.751 contextual ribbon header accent color (CSS hex). */
  accentColor: string;
  /** Human-readable condition that surfaces this contextual tab. */
  activationTrigger: string;
  /** Ordered ribbon groups shown when the contextual tab is active. */
  groups: readonly StudioContextualTabGroup[];
  /** Concise summary of the contextual tab's purpose. */
  description: string;
}

export interface StudioContextualTabContext {
  /** Class name of the currently selected Instance (e.g. `Frame`, `Terrain`, `Humanoid`). */
  selectedClassName?: string | null;
  /** Optional full list of selected class names when multi-selecting Instances. */
  selectedClassNames?: readonly (string | null | undefined)[] | null;
  /**
   * Optional immediate child class names of the selected container
   * (e.g. `Humanoid`/`Animator` inside a Character `Model`).
   */
  selectedChildClassNames?: readonly (string | null | undefined)[] | null;
  /** Truthy when a ScriptEditor document tab is currently active. */
  activeScriptTab?: boolean | string | number | null;
  /** True when the editor is showing a Script diff comparison view. */
  diffMode?: boolean;
  /** True when the Terrain Editor dock/tool is open. */
  terrainEditorOpen?: boolean;
  /** True when the Animation Editor dock/tool is open. */
  animationEditorOpen?: boolean;
  /** True when the Avatar Setup / Previewer tool is open. */
  avatarPreviewOpen?: boolean;
  /** True when physics constraint details / simulation debug overlay is active. */
  physicsModeActive?: boolean;
}

export interface StudioContextualTabSpecInput {
  ribbon?: {
    contextualTabs?: readonly string[];
  };
}

export interface StudioContextualTabSpecDelta {
  specCount: number;
  registryCount: number;
  missingCount: number;
  extraCount: number;
  missing: string[];
  extra: string[];
  orderMatches: boolean;
}

/**
 * Roblox Studio 0.751 GuiObject, LayerCollector, UIComponent, and Styling class
 * names that activate the `UI` contextual ribbon tab when selected.
 */
export const GUI_OBJECT_CLASS_NAMES: ReadonlySet<string> = new Set([
  'GuiBase',
  'GuiBase2d',
  'GuiObject',
  'GuiButton',
  'GuiLabel',
  'LayerCollector',
  'Frame',
  'ScrollingFrame',
  'CanvasGroup',
  'TextLabel',
  'TextButton',
  'TextBox',
  'ImageLabel',
  'ImageButton',
  'VideoFrame',
  'ViewportFrame',
  'Path2D',
  'ParticleEmitter2D',
  'ScreenGui',
  'BillboardGui',
  'SurfaceGui',
  'SurfaceGuiBase',
  'AdGui',
  'StarterGui',
  'UIBase',
  'UIComponent',
  'UILayout',
  'UIGridStyleLayout',
  'UIConstraint',
  'UIListLayout',
  'UIGridLayout',
  'UIPageLayout',
  'UITableLayout',
  'UIAspectRatioConstraint',
  'UISizeConstraint',
  'UITextSizeConstraint',
  'UIPadding',
  'UICorner',
  'UIStroke',
  'UIGradient',
  'UIScale',
  'UIFlexItem',
  'UIDragDetector',
  'UIBlur',
  'UIShadow',
  'StyleBase',
  'StyleSheet',
  'StyleRule',
  'StyleDerive',
  'StyleLink',
  'StyleQuery',
]);

/**
 * Roblox Studio 0.751 Terrain and environmental voxel class names that activate
 * the `Terrain` contextual ribbon tab when selected.
 */
export const TERRAIN_CLASS_NAMES: ReadonlySet<string> = new Set([
  'Terrain',
  'TerrainRegion',
  'TerrainDetail',
  'Clouds',
  'MaterialVariant',
  'MaterialService',
]);

/**
 * Roblox Studio 0.751 Animation, Rigging, and Curve class names that activate
 * the `Animation` contextual ribbon tab when selected.
 */
export const ANIMATION_CLASS_NAMES: ReadonlySet<string> = new Set([
  'Animator',
  'Animation',
  'AnimationController',
  'AnimationTrack',
  'AnimationClip',
  'KeyframeSequence',
  'CurveAnimation',
  'Keyframe',
  'Pose',
  'NumberPose',
  'FloatCurve',
  'MarkerCurve',
  'EulerRotationCurve',
  'Vector3Curve',
  'RotationCurve',
  'AnimationRigData',
  'AnimationConstraint',
  'FaceControls',
  'IKControl',
  'Motor6D',
  'Bone',
]);

/**
 * Roblox Studio 0.751 Avatar, Humanoid, and Layered Clothing class names that
 * activate the `Avatar` contextual ribbon tab when selected.
 */
export const AVATAR_CLASS_NAMES: ReadonlySet<string> = new Set([
  'Humanoid',
  'HumanoidDescription',
  'Accessory',
  'AccessoryDescription',
  'BodyPartDescription',
  'Shirt',
  'Pants',
  'ShirtGraphic',
  'WrapLayer',
  'WrapTarget',
  'WrapDeformer',
  'WrapTextureTransfer',
  'BodyColors',
  'CharacterMesh',
  'Hat',
  'StarterPlayer',
  'StarterCharacterScripts',
  'AvatarEditorService',
]);

/**
 * Roblox Studio 0.751 Physics Constraint, Mover, Sensor, and Joint class names
 * that activate the `Physics` contextual ribbon tab when selected.
 */
export const PHYSICS_CLASS_NAMES: ReadonlySet<string> = new Set([
  'Constraint',
  'SlidingBallConstraint',
  'WeldConstraint',
  'RigidConstraint',
  'HingeConstraint',
  'BallSocketConstraint',
  'PrismaticConstraint',
  'CylindricalConstraint',
  'UniversalConstraint',
  'PlaneConstraint',
  'RodConstraint',
  'RopeConstraint',
  'SpringConstraint',
  'TorsionSpringConstraint',
  'NoCollisionConstraint',
  'AlignPosition',
  'AlignOrientation',
  'LinearVelocity',
  'AngularVelocity',
  'VectorForce',
  'Torque',
  'LineForce',
  'Attachment',
  'DragDetector',
  'BuoyancySensor',
  'FluidForceSensor',
  'ControllerManager',
  'ControllerPartSensor',
  'GroundController',
  'AirController',
  'ClimbController',
  'SwimController',
  'Weld',
  'Snap',
  'Motor',
  'ManualWeld',
  'ManualGlue',
  'Glue',
  'Rotate',
  'RotateP',
  'RotateV',
  'VelocityMotor',
]);

/**
 * Roblox Studio 0.751 LuaSourceContainer class names associated with the
 * `Script` contextual ribbon tab.
 */
export const SCRIPT_CLASS_NAMES: ReadonlySet<string> = new Set([
  'LuaSourceContainer',
  'BaseScript',
  'Script',
  'LocalScript',
  'ModuleScript',
  'AuroraScript',
]);

/**
 * Pure helper returning whether `className` is a LuaSourceContainer/Script-family
 * class associated with the `Script` contextual tab.
 */
export function isScriptClass(className?: string | null): boolean {
  if (!className) return false;
  return SCRIPT_CLASS_NAMES.has(className.trim());
}

/**
 * Pure helper returning whether `className` is a GuiObject/UI-family class that
 * should activate the `UI` contextual tab.
 */
export function isGuiObjectClass(className?: string | null): boolean {
  if (!className) return false;
  return GUI_OBJECT_CLASS_NAMES.has(className.trim());
}

/**
 * Pure helper returning whether `className` is a Terrain-family class that
 * should activate the `Terrain` contextual tab.
 */
export function isTerrainClass(className?: string | null): boolean {
  if (!className) return false;
  return TERRAIN_CLASS_NAMES.has(className.trim());
}

/**
 * Pure helper returning whether `className` is an Animation-family class that
 * should activate the `Animation` contextual tab.
 */
export function isAnimationClass(className?: string | null): boolean {
  if (!className) return false;
  return ANIMATION_CLASS_NAMES.has(className.trim());
}

/**
 * Pure helper returning whether `className` is an Avatar/Humanoid-family class
 * that should activate the `Avatar` contextual tab.
 */
export function isAvatarClass(className?: string | null): boolean {
  if (!className) return false;
  return AVATAR_CLASS_NAMES.has(className.trim());
}

/**
 * Pure helper returning whether `className` is a Physics Constraint/Joint-family
 * class that should activate the `Physics` contextual tab.
 */
export function isPhysicsClass(className?: string | null): boolean {
  if (!className) return false;
  return PHYSICS_CLASS_NAMES.has(className.trim());
}

function collectSelectedClasses(ctx: StudioContextualTabContext): string[] {
  const out: string[] = [];
  if (ctx.selectedClassName) {
    const trimmed = ctx.selectedClassName.trim();
    if (trimmed) out.push(trimmed);
  }
  if (Array.isArray(ctx.selectedClassNames)) {
    for (const cls of ctx.selectedClassNames) {
      if (cls) {
        const trimmed = cls.trim();
        if (trimmed) out.push(trimmed);
      }
    }
  }
  return out;
}

function collectSelectedChildClasses(ctx: StudioContextualTabContext): string[] {
  const out: string[] = [];
  if (Array.isArray(ctx.selectedChildClassNames)) {
    for (const cls of ctx.selectedChildClassNames) {
      if (cls) {
        const trimmed = cls.trim();
        if (trimmed) out.push(trimmed);
      }
    }
  }
  return out;
}

/**
 * Declarative definitions for Roblox Studio 0.751 contextual ribbon tabs:
 * `UI`, `scriptMenu`, `diffMenu`, `terrainMenu`, `animationMenu`, `avatarMenu`,
 * and `physicsMenu`.
 */
export const STUDIO_CONTEXTUAL_TABS: readonly StudioContextualTabDef[] = [
  {
    id: 'UI',
    label: 'UI',
    accentColor: '#3B82F6',
    activationTrigger: 'GuiObject selection',
    description:
      'Layout, insertion, alignment, styling, and visibility tools shown when ' +
      'a GuiObject, LayerCollector, UIComponent, or Style object is selected.',
    groups: [
      {
        id: 'insert',
        label: 'Insert',
        actions: [
          {
            id: 'uiInsertScreenGuiAction',
            label: 'ScreenGui',
            shortcut: null,
            description: 'Insert a ScreenGui container into StarterGui.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'ScreenGui',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'ScreenGui' },
          },
          {
            id: 'uiInsertFrameAction',
            label: 'Frame',
            shortcut: null,
            description: 'Insert a Frame into the selected GUI container.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'insertFrameAction',
            uiActionId: 'insertFrameAction',
          },
          {
            id: 'uiInsertTextLabelAction',
            label: 'TextLabel',
            shortcut: null,
            description: 'Insert a TextLabel into the selected GUI container.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'insertTextLabelAction',
            uiActionId: 'insertTextLabelAction',
          },
          {
            id: 'uiInsertTextButtonAction',
            label: 'TextButton',
            shortcut: null,
            description: 'Insert a TextButton into the selected GUI container.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'insertTextButtonAction',
            uiActionId: 'insertTextButtonAction',
          },
          {
            id: 'uiInsertImageLabelAction',
            label: 'ImageLabel',
            shortcut: null,
            description: 'Insert an ImageLabel into the selected GUI container.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'ImageLabel',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'ImageLabel' },
          },
          {
            id: 'uiInsertScrollingFrameAction',
            label: 'ScrollingFrame',
            shortcut: null,
            description: 'Insert a ScrollingFrame into the selected GUI container.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'ScrollingFrame',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'ScrollingFrame' },
          },
          {
            id: 'uiInsertTextBoxAction',
            label: 'TextBox',
            shortcut: null,
            description: 'Insert a TextBox input control into the selected GUI container.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'TextBox',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'TextBox' },
          },
          {
            id: 'uiInsertImageButtonAction',
            label: 'ImageButton',
            shortcut: null,
            description: 'Insert an ImageButton into the selected GUI container.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'ImageButton',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'ImageButton' },
          },
          {
            id: 'uiInsertCanvasGroupAction',
            label: 'CanvasGroup',
            shortcut: null,
            description: 'Insert a CanvasGroup for grouped transparency and clipping.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'CanvasGroup',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'CanvasGroup' },
          },
          {
            id: 'uiInsertBillboardGuiAction',
            label: 'BillboardGui',
            shortcut: null,
            description: 'Insert a world-space BillboardGui onto the selected BasePart.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'BillboardGui',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'BillboardGui' },
          },
          {
            id: 'uiInsertSurfaceGuiAction',
            label: 'SurfaceGui',
            shortcut: null,
            description: 'Insert a SurfaceGui attached to a face of the selected BasePart.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'SurfaceGui',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'SurfaceGui' },
          },
          {
            id: 'uiInsertViewportFrameAction',
            label: 'ViewportFrame',
            shortcut: null,
            description: 'Insert a ViewportFrame to render 3D objects inside a 2D UI.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'ViewportFrame',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'ViewportFrame' },
          },
          {
            id: 'uiInsertVideoFrameAction',
            label: 'VideoFrame',
            shortcut: null,
            description: 'Insert a VideoFrame to play video assets inside a 2D UI.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'VideoFrame',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'VideoFrame' },
          },
          {
            id: 'uiInsertAdGuiAction',
            label: 'AdGui',
            shortcut: null,
            description: 'Insert an AdGui surface onto a BasePart.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AdGui',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'AdGui' },
          },
        ],
      },
      {
        id: 'layout',
        label: 'Layout',
        actions: [
          {
            id: 'uiAlignToolAction',
            label: 'Align Tool',
            shortcut: null,
            description: 'Open the interactive Align Tool panel.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'AlignTool',
            viewId: 'align_tool',
            uiActionId: 'alignToolAction',
            activeStateKey: 'alignTool',
          },
          {
            id: 'uiAlignLeftAction',
            label: 'Align Left',
            shortcut: null,
            description: 'Align selected GuiObjects along their left edge.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiAlignLeftAction',
            minSelectionCount: 1,
          },
          {
            id: 'uiAlignCenterAction',
            label: 'Align Center',
            shortcut: null,
            description: 'Center selected GuiObjects horizontally.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiAlignCenterAction',
            minSelectionCount: 1,
          },
          {
            id: 'uiAlignRightAction',
            label: 'Align Right',
            shortcut: null,
            description: 'Align selected GuiObjects along their right edge.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiAlignRightAction',
            minSelectionCount: 1,
          },
          {
            id: 'uiAlignTopAction',
            label: 'Align Top',
            shortcut: null,
            description: 'Align selected GuiObjects along their top edge.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiAlignTopAction',
            minSelectionCount: 1,
          },
          {
            id: 'uiAlignMiddleAction',
            label: 'Align Middle',
            shortcut: null,
            description: 'Center selected GuiObjects vertically.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiAlignMiddleAction',
            minSelectionCount: 1,
          },
          {
            id: 'uiAlignBottomAction',
            label: 'Align Bottom',
            shortcut: null,
            description: 'Align selected GuiObjects along their bottom edge.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiAlignBottomAction',
            minSelectionCount: 1,
          },
          {
            id: 'uiDistributeHorizontalAction',
            label: 'Distribute H',
            shortcut: null,
            description: 'Distribute selected GuiObjects evenly horizontally.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiDistributeHorizontalAction',
            minSelectionCount: 2,
          },
          {
            id: 'uiDistributeVerticalAction',
            label: 'Distribute V',
            shortcut: null,
            description: 'Distribute selected GuiObjects evenly vertically.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignTool',
            uiActionId: 'uiDistributeVerticalAction',
            minSelectionCount: 2,
          },
          {
            id: 'uiSizeToFitAction',
            label: 'Size to Fit',
            shortcut: null,
            description: 'Resize the selected GuiObject to fit its children or text.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Scale',
            uiActionId: 'uiSizeToFitAction',
            minSelectionCount: 1,
          },
        ],
      },
      {
        id: 'constraints',
        label: 'Constraints & Style',
        actions: [
          {
            id: 'uiAddUIListLayoutAction',
            label: 'List Layout',
            shortcut: null,
            description: 'Add a UIListLayout child to arrange siblings automatically.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'insertUiLayoutAction',
            uiActionId: 'insertUiLayoutAction',
          },
          {
            id: 'uiAddAspectRatioConstraintAction',
            label: 'Aspect Ratio',
            shortcut: null,
            description: 'Add a UIAspectRatioConstraint child to preserve proportions.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'insertUiConstraintAction',
            uiActionId: 'insertUiConstraintAction',
          },
          {
            id: 'uiAddAppearanceAction',
            label: 'UICorner',
            shortcut: null,
            description: 'Add a UICorner appearance modifier to the selected GuiObject.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'insertUiAppearanceAction',
            uiActionId: 'insertUiAppearanceAction',
          },
          {
            id: 'uiAddUIStrokeAction',
            label: 'UIStroke',
            shortcut: null,
            description: 'Add a UIStroke border or text outline modifier.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Appearance',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'UIStroke' },
          },
          {
            id: 'uiAddUIPaddingAction',
            label: 'UIPadding',
            shortcut: null,
            description: 'Add a UIPadding inset spacing modifier.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Layout',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'UIPadding' },
          },
          {
            id: 'uiAddUIGridLayoutAction',
            label: 'Grid Layout',
            shortcut: null,
            description: 'Add a UIGridLayout to arrange child GuiObjects in a grid.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Layout',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'UIGridLayout' },
          },
          {
            id: 'uiAnimatedImageImporterAction',
            label: 'Animated Image',
            shortcut: null,
            description: 'Import an animated image sprite sheet for 2D UI.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'animatedImageImporterAction',
            uiActionId: 'animatedImageImporterAction',
          },
          {
            id: 'uiStyleEditorAction',
            label: 'Style Editor',
            shortcut: null,
            description: 'Open the Studio 0.751 UI Style Editor for StyleSheets and StyleRules.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'styleEditorAction',
            viewId: 'style_editor',
            uiActionId: 'styleEditorAction',
            activeStateKey: 'styleEditor',
          },
        ],
      },
      {
        id: 'display',
        label: 'Display',
        actions: [
          {
            id: 'uiToggleVisibilityAction',
            label: 'Visible',
            shortcut: null,
            description: 'Toggle the Visible property / StarterGui overlay visibility.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleUIVisibilityAction',
            uiActionId: 'uiToggleVisibilityAction',
            activeStateKey: 'uiVisible',
          },
          {
            id: 'uiToggleGridAction',
            label: 'UI Grid',
            shortcut: null,
            description: 'Toggle the 2D layout grid overlay in the viewport.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            uiActionId: 'uiToggleGridAction',
            activeStateKey: 'uiGrid',
          },
          {
            id: 'uiDeviceEmulatorAction',
            label: 'Device Emulator',
            shortcut: null,
            description: 'Preview UI layout across mobile, tablet, and console safe areas.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'deviceEmulatorToggleAction',
            uiActionId: 'uiDeviceEmulatorAction',
            activeStateKey: 'deviceEmulator',
          },
          {
            id: 'uiPlayerEmulatorAction',
            label: 'Player Emulator',
            shortcut: null,
            description: 'Simulate player locale, country, and policy settings for UI testing.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'playerEmulatorToggleAction',
            viewId: 'player_emulator',
            uiActionId: 'playerEmulatorToggleAction',
            activeStateKey: 'playerEmulator',
          },
        ],
      },
    ],
  },
  {
    id: 'scriptMenu',
    label: 'Script',
    accentColor: '#00A2FF',
    activationTrigger: 'Active ScriptEditor tab',
    description:
      'Editing, search, formatting, navigation, and debugging tools shown when a ScriptEditor tab is active.',
    groups: [
      {
        id: 'clipboard',
        label: 'Clipboard',
        actions: [
          {
            id: 'scriptMenuPasteAction',
            label: 'Paste',
            shortcut: 'Ctrl+V',
            description: 'Paste clipboard text into the active ScriptEditor.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'Paste',
            uiActionId: 'EditPaste',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuCutAction',
            label: 'Cut',
            shortcut: 'Ctrl+X',
            description: 'Cut selected text from the active ScriptEditor.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Cut',
            uiActionId: 'EditCut',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuCopyAction',
            label: 'Copy',
            shortcut: 'Ctrl+C',
            description: 'Copy selected text from the active ScriptEditor.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Copy',
            uiActionId: 'EditCopy',
            requiresActiveScript: true,
          },
        ],
      },
      {
        id: 'find',
        label: 'Find',
        actions: [
          {
            id: 'scriptMenuFindAction',
            label: 'Find',
            shortcut: 'Ctrl+F',
            description: 'Open Find in the active ScriptEditor document.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'scriptMenuFindAction',
            viewId: 'find_replace',
            uiActionId: 'scriptMenuFindAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuReplaceAction',
            label: 'Replace',
            shortcut: 'Ctrl+H',
            description: 'Open Find and Replace in the active ScriptEditor document.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleFindReplaceWidgetAction',
            viewId: 'find_replace',
            uiActionId: 'scriptMenuReplaceAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuFindAllAction',
            label: 'Find All',
            shortcut: 'Ctrl+Shift+F',
            description: 'Search and replace across all scripts in the experience.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'FindAll',
            viewId: 'find_replace',
            uiActionId: 'findInScriptsAction',
          },
          {
            id: 'scriptMenuGoToLineAction',
            label: 'Go to Line',
            shortcut: 'Ctrl+G',
            description: 'Jump the ScriptEditor caret to a specific line number.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'scriptMenuGoToLineAction',
            uiActionId: 'scriptMenuGoToLineAction',
            requiresActiveScript: true,
          },
        ],
      },
      {
        id: 'edit',
        label: 'Edit',
        actions: [
          {
            id: 'scriptMenuCommentSelectionAction',
            label: 'Comment Selection',
            shortcut: 'Ctrl+/',
            description: 'Toggle Luau line comments for the selected lines.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'CodeSnippet',
            uiActionId: 'scriptMenuCommentSelectionAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuIndentSelectionAction',
            label: 'Indent',
            shortcut: 'Tab',
            description: 'Increase indentation for the selected lines.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Forward',
            uiActionId: 'scriptMenuIndentSelectionAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuOutdentSelectionAction',
            label: 'Outdent',
            shortcut: 'Shift+Tab',
            description: 'Decrease indentation for the selected lines.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Back',
            uiActionId: 'scriptMenuOutdentSelectionAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuFormatDocumentAction',
            label: 'Format Document',
            shortcut: 'Alt+Shift+F',
            description: 'Format the entire active Luau script.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'scriptMenuFormatDocumentAction',
            uiActionId: 'scriptMenuFormatDocumentAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuFormatSelectionAction',
            label: 'Format Selection',
            shortcut: null,
            description: 'Format the currently selected Luau lines.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'FormatSelection',
            uiActionId: 'formatSelectionAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuFoldAllAction',
            label: 'Fold All',
            shortcut: null,
            description: 'Collapse all foldable Luau code blocks.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Back',
            uiActionId: 'collapseAllFoldsAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuUnfoldAllAction',
            label: 'Unfold All',
            shortcut: null,
            description: 'Expand all collapsed Luau code blocks.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Forward',
            uiActionId: 'expandAllFoldsAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuWordWrapAction',
            label: 'Word Wrap',
            shortcut: 'Alt+Z',
            description: 'Toggle soft line wrapping in the Script Editor.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Format',
            uiActionId: 'toggleWordWrapAction',
            activeStateKey: 'wordWrap',
          },
          {
            id: 'scriptMenuWhitespaceAction',
            label: 'Whitespace',
            shortcut: null,
            description: 'Toggle visible whitespace markers in the Script Editor.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'GoToLine',
            uiActionId: 'toggleWhitespaceAction',
            activeStateKey: 'showWhitespace',
          },
        ],
      },
      {
        id: 'navigation',
        label: 'Navigation',
        actions: [
          {
            id: 'scriptMenuNavigateBackAction',
            label: 'Back',
            shortcut: 'Alt+Left',
            description: 'Navigate to the previous script location or tab.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'scriptNavigateBackAction',
            uiActionId: 'scriptNavigateBackAction',
          },
          {
            id: 'scriptMenuNavigateForwardAction',
            label: 'Forward',
            shortcut: 'Alt+Right',
            description: 'Navigate to the next script location or tab.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'scriptNavigateForwardAction',
            uiActionId: 'scriptNavigateForwardAction',
          },
          {
            id: 'scriptMenuGoToDefinitionAction',
            label: 'Go to Definition',
            shortcut: 'F12',
            description: 'Jump to the declaration of the symbol under the caret.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'FindNext',
            uiActionId: 'goToDefinitionAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuToggleBookmarkAction',
            label: 'Bookmark',
            shortcut: 'Ctrl+F2',
            description: 'Toggle a navigation bookmark on the current script line.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'FindNext',
            uiActionId: 'toggleBookmarkAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuFindAllReferencesAction',
            label: 'Find References',
            shortcut: 'Shift+F12',
            description: 'List all references to the symbol under the caret.',
            status: 'CAPABILITY-GATED',
            size: 'small',
            iconKey: 'FindAll',
            requiresActiveScript: true,
            requiredCapability: 'luau-language-server',
            gatedReason:
              'Requires the Luau analysis/language server backend for workspace-wide symbol indexing.',
          },
        ],
      },
      {
        id: 'debug',
        label: 'Debug',
        actions: [
          {
            id: 'scriptMenuRunAction',
            label: 'Run Script',
            shortcut: null,
            description: 'Execute the active Luau script in the studio runtime.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'executeScriptAction',
            uiActionId: 'executeScriptAction',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuAnalysisAction',
            label: 'Analysis',
            shortcut: null,
            description: 'Toggle the Script Analysis diagnostics panel.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'toggleScriptAnalysisAction',
            viewId: 'script_analysis',
            uiActionId: 'toggleScriptAnalysisAction',
            activeStateKey: 'scriptAnalysis',
          },
          {
            id: 'scriptMenuToggleBreakpointAction',
            label: 'Toggle Breakpoint',
            shortcut: 'F9',
            description: 'Add or remove a breakpoint on the current line.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleBreakpointsAction',
            viewId: 'breakpoints',
            uiActionId: 'scriptMenuToggleBreakpointAction',
            activeStateKey: 'breakpoints',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuStepIntoAction',
            label: 'Step Into',
            shortcut: 'F11',
            description: 'Step into the function call at the current debug line.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'StepInto',
            uiActionId: 'stepIntoActionV2',
            requiresPausedSim: true,
          },
          {
            id: 'scriptMenuStepOverAction',
            label: 'Step Over',
            shortcut: 'F10',
            description: 'Step over the current statement while debugging.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'StepOver',
            uiActionId: 'stepOverActionV2',
            requiresPausedSim: true,
          },
          {
            id: 'scriptMenuStepOutAction',
            label: 'Step Out',
            shortcut: 'Shift+F11',
            description: 'Step out of the current function frame.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'StepOut',
            uiActionId: 'stepOutActionV2',
            requiresPausedSim: true,
          },
          {
            id: 'scriptMenuCallStackAction',
            label: 'Call Stack',
            shortcut: null,
            description: 'Toggle the Call Stack debugger dock.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleCallStackAction',
            viewId: 'call_stack',
            uiActionId: 'toggleCallStackAction',
            activeStateKey: 'callStack',
          },
          {
            id: 'scriptMenuWatchAction',
            label: 'Watch',
            shortcut: null,
            description: 'Toggle the Watch expressions debugger dock.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleWatchAction',
            viewId: 'watch',
            uiActionId: 'toggleWatchAction',
            activeStateKey: 'watch',
          },
          {
            id: 'scriptMenuRemoteDebuggerAction',
            label: 'Remote Debugger',
            shortcut: null,
            description: 'Toggle the Remote Debugger dock for live server/client Play-Test inspection.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'remoteDebugDockWidgetAction',
            viewId: 'remote_debugger',
            uiActionId: 'remoteDebugDockWidgetAction',
            activeStateKey: 'remoteDebugger',
          },
          {
            id: 'scriptMenuResumeSimulationAction',
            label: 'Resume',
            shortcut: 'F5',
            description: 'Resume script and simulation execution from a paused breakpoint.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Resume',
            uiActionId: 'simulationResumeActionV2',
            requiresPausedSim: true,
          },
          {
            id: 'scriptMenuPauseSimulationAction',
            label: 'Pause',
            shortcut: null,
            description: 'Pause the active Play-Test simulation to inspect script state.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Pause',
            uiActionId: 'simulationPauseActionV2',
            requiresRunningSim: true,
          },
          {
            id: 'scriptMenuReloadScriptAction',
            label: 'Reload Script',
            shortcut: 'Ctrl+Alt+R',
            description: 'Reload the edited script inside the active DataModel.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Resume',
            uiActionId: 'RELOADSCRIPT_ScriptingCmd',
            requiresActiveScript: true,
          },
          {
            id: 'scriptMenuPerformanceAction',
            label: 'Performance',
            shortcut: null,
            description: 'Toggle the Script Performance profiler panel.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'togglePerformanceAction',
            viewId: 'script_performance',
            uiActionId: 'togglePerformanceAction',
            activeStateKey: 'scriptPerformance',
          },
          {
            id: 'scriptMenuRecoveryAction',
            label: 'Script Recovery',
            shortcut: null,
            description: 'Open Script Recovery to restore auto-saved script drafts.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleScriptRecoveryDockAction',
            viewId: 'script_recovery',
            uiActionId: 'toggleScriptRecoveryDockAction',
            activeStateKey: 'scriptRecovery',
          },
          {
            id: 'scriptMenuCodeSnippetsAction',
            label: 'Code Snippets',
            shortcut: null,
            description: 'Toggle the reusable Luau Code Snippets dock.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleCodeSnippetsDockAction',
            viewId: 'code_snippets',
            uiActionId: 'toggleCodeSnippetsDockAction',
            activeStateKey: 'codeSnippets',
          },
          {
            id: 'scriptMenuBreakAllErrorsAction',
            label: 'Break All Errors',
            shortcut: null,
            description: 'Break debugger execution on all Luau runtime errors.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Breakpoints',
            uiActionId: 'breakOnAllScriptErrorsAction',
          },
          {
            id: 'scriptMenuBreakUnhandledErrorsAction',
            label: 'Break Unhandled',
            shortcut: null,
            description: 'Break debugger execution only on unhandled Luau errors.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Breakpoints',
            uiActionId: 'breakOnUnhandledScriptErrorsAction',
          },
          {
            id: 'scriptMenuNeverBreakErrorsAction',
            label: 'Never Break',
            shortcut: null,
            description: 'Do not automatically break on Luau runtime errors.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Breakpoints',
            uiActionId: 'neverBreakOnScriptErrorsAction',
          },
        ],
      },
    ],
  },
  {
    id: 'diffMenu',
    label: 'Diff',
    accentColor: '#F59E0B',
    activationTrigger: 'Script diff view',
    description:
      'Hunk navigation, view options, and resolution tools shown when comparing two versions of a Script.',
    groups: [
      {
        id: 'navigate',
        label: 'Navigate',
        actions: [
          {
            id: 'diffMenuPrevChangeAction',
            label: 'Previous Change',
            shortcut: 'Shift+F7',
            description: 'Jump to the previous diff hunk.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'FindPrevious',
            uiActionId: 'diffMenuPrevChangeAction',
            requiresDiffMode: true,
          },
          {
            id: 'diffMenuNextChangeAction',
            label: 'Next Change',
            shortcut: 'F7',
            description: 'Jump to the next diff hunk.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'FindNext',
            uiActionId: 'diffMenuNextChangeAction',
            requiresDiffMode: true,
          },
        ],
      },
      {
        id: 'view',
        label: 'View',
        actions: [
          {
            id: 'diffMenuToggleSideBySideAction',
            label: 'Side-by-Side',
            shortcut: null,
            description: 'Switch between unified inline and side-by-side diff layouts.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Format',
            uiActionId: 'diffMenuToggleSideBySideAction',
            activeStateKey: 'diffSideBySide',
            requiresDiffMode: true,
          },
          {
            id: 'diffMenuToggleWhitespaceAction',
            label: 'Ignore Whitespace',
            shortcut: null,
            description: 'Toggle whether whitespace-only changes are highlighted.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'GoToLine',
            uiActionId: 'diffMenuToggleWhitespaceAction',
            activeStateKey: 'diffIgnoreWhitespace',
            requiresDiffMode: true,
          },
          {
            id: 'diffMenuToggleWordWrapAction',
            label: 'Word Wrap',
            shortcut: 'Alt+Z',
            description: 'Toggle soft line wrapping inside the diff panes.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Format',
            uiActionId: 'diffMenuToggleWordWrapAction',
            activeStateKey: 'diffWordWrap',
            requiresDiffMode: true,
          },
        ],
      },
      {
        id: 'resolve',
        label: 'Resolve',
        actions: [
          {
            id: 'diffMenuRevertChangeAction',
            label: 'Revert Change',
            shortcut: null,
            description: 'Revert the selected diff hunk to the baseline revision.',
            status: 'CAPABILITY-GATED',
            size: 'small',
            iconKey: 'Undo',
            requiresDiffMode: true,
            requiredCapability: 'script-version-history',
            gatedReason:
              'Requires a connected revision-history backend to apply baseline hunk rollbacks.',
          },
          {
            id: 'diffMenuAcceptAllAction',
            label: 'Accept All',
            shortcut: null,
            description: 'Apply all incoming changes from the compared revision.',
            status: 'CAPABILITY-GATED',
            size: 'small',
            iconKey: 'Resume',
            requiresDiffMode: true,
            requiredCapability: 'script-version-history',
            gatedReason:
              'Requires a connected revision-history backend to commit merged script revisions.',
          },
          {
            id: 'diffMenuCloseDiffAction',
            label: 'Close Diff',
            shortcut: 'Escape',
            description: 'Exit the script diff view and return to the active editor.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'close',
            uiActionId: 'diffMenuCloseDiffAction',
            requiresDiffMode: true,
          },
        ],
      },
    ],
  },
  {
    id: 'terrainMenu',
    label: 'Terrain',
    accentColor: '#10B981',
    activationTrigger: 'Terrain selection or Terrain Editor active',
    description:
      'Voxel terrain authoring, material palette, environment, and visualization ' +
      'tools shown when Terrain is selected or Terrain Editor is open.',
    groups: [
      {
        id: 'terrain-editor',
        label: 'Editor',
        actions: [
          {
            id: 'terrainToggleEditorAction',
            label: 'Terrain Editor',
            shortcut: null,
            description: 'Toggle the Terrain Editor dock for sculpting, painting, and generating voxels.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'toggleTerrainToolsDockAction',
            viewId: 'terrain_editor',
            uiActionId: 'toggleTerrainToolsDockAction',
            activeStateKey: 'terrainEditor',
          },
          {
            id: 'terrainPaletteAction',
            label: 'Terrain Palette',
            shortcut: null,
            description: 'Open the Terrain material palette and biome brush presets.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Terrain',
            viewId: 'terrain_editor',
            uiActionId: 'terrainPaletteEditorAction',
          },
        ],
      },
      {
        id: 'terrain-materials',
        label: 'Materials & Environment',
        actions: [
          {
            id: 'terrainMaterialManagerAction',
            label: 'Material Manager',
            shortcut: null,
            description: 'Open Material Manager to customize Terrain MaterialVariants.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'materialManagerAction',
            viewId: 'material_manager',
            uiActionId: 'materialManagerAction',
            activeStateKey: 'materialManager',
          },
          {
            id: 'terrainMaterialGeneratorAction',
            label: 'Material Generator',
            shortcut: null,
            description: 'Generate PBR textures and surface variants for Terrain materials.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'materialGeneratorAction',
            uiActionId: 'materialGeneratorAction',
          },
          {
            id: 'terrainGlobalWindAction',
            label: 'Global Wind',
            shortcut: null,
            description: 'Configure global wind direction and speed affecting grass and clouds.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleGlobalWindControlDockAction',
            viewId: 'global_wind',
            uiActionId: 'toggleGlobalWindControlDockAction',
            activeStateKey: 'globalWind',
          },
        ],
      },
      {
        id: 'terrain-view',
        label: 'View',
        actions: [
          {
            id: 'terrainToggleGridAction',
            label: '3D Grid',
            shortcut: null,
            description: 'Toggle the 3D world grid overlay when sculpting terrain.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            uiActionId: 'toggle3DGridAction',
            activeStateKey: 'show3DGrid',
          },
          {
            id: 'terrainToggleGridMaterialAction',
            label: 'Grid Material',
            shortcut: null,
            description: 'Toggle measurement grid material overlay on surfaces.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleGridMaterialAction',
            uiActionId: 'toggleGridMaterialAction',
            activeStateKey: 'gridMaterial',
          },
          {
            id: 'terrainToggleWireframeAction',
            label: 'Wireframe',
            shortcut: null,
            description: 'Toggle wireframe rendering to inspect terrain mesh density.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleWireframeRenderingAction',
            uiActionId: 'toggleWireframeRenderingAction',
            activeStateKey: 'wireframe',
          },
        ],
      },
    ],
  },
  {
    id: 'animationMenu',
    label: 'Animation',
    accentColor: '#A855F7',
    activationTrigger: 'Animation or Rig selection',
    description:
      'Keyframe editing, rigging, adaptive animation, and curve tools shown when ' +
      'an Animator, Animation, KeyframeSequence, Motor6D, or Bone is selected.',
    groups: [
      {
        id: 'animation-authoring',
        label: 'Authoring',
        actions: [
          {
            id: 'animationOpenEditorAction',
            label: 'Animation Editor',
            shortcut: null,
            description: 'Open the Animation Editor timeline for the selected rig.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'animationEditorAction',
            viewId: 'animation_editor',
            uiActionId: 'animationEditorAction',
            activeStateKey: 'animationEditor',
          },
          {
            id: 'animationGraphEditorAction',
            label: 'Animation Graph',
            shortcut: null,
            description: 'Open the Studio 0.751 Animation Graph Editor for blend trees and states.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'animationGraphEditorAction',
            uiActionId: 'animationGraphEditorAction',
          },
          {
            id: 'animationAdaptiveSupportAction',
            label: 'Adaptive Animation',
            shortcut: null,
            description: 'Configure Adaptive Animation retargeting and rig remap support.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'adaptiveAnimationSupportAction',
            uiActionId: 'adaptiveAnimationSupportAction',
          },
        ],
      },
      {
        id: 'animation-rigging',
        label: 'Rigging',
        actions: [
          {
            id: 'animationRigBuilderAction',
            label: 'Rig Builder',
            shortcut: null,
            description: 'Insert a prebuilt R15 or R6 character rig into Workspace.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'rigBuilderAction',
            uiActionId: 'rigBuilderAction',
          },
          {
            id: 'animationInsertConstraintAction',
            label: 'Animation Constraint',
            shortcut: null,
            description: 'Insert an AnimationConstraint to couple physics and animation poses.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AnimationConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'AnimationConstraint' },
          },
          {
            id: 'animationInsertBoneAction',
            label: 'Bone',
            shortcut: null,
            description: 'Insert a skeletal Bone child for skinned MeshPart deformation.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Bone',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'Bone' },
          },
          {
            id: 'animationInsertIKControlAction',
            label: 'IKControl',
            shortcut: null,
            description: 'Insert an IKControl solver under the selected Humanoid or AnimationController.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Animation',
            uiActionId: 'InsertObject',
            commandArgs: { className: 'IKControl' },
          },
          {
            id: 'animationBakeAction',
            label: 'Bake Animation',
            shortcut: null,
            description: 'Bake procedural or IK animation curves into keyframes.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Animation',
            uiActionId: 'AnimationBake',
          },
          {
            id: 'animationImportAction',
            label: 'Import Animation',
            shortcut: null,
            description: 'Import an animation asset or FBX clip onto the active rig.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Import3D',
            uiActionId: 'AnimationImport',
          },
          {
            id: 'animationExportAction',
            label: 'Export Animation',
            shortcut: null,
            description: 'Export the active KeyframeSequence or CurveAnimation asset.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Publish',
            uiActionId: 'AnimationExport',
          },
        ],
      },
    ],
  },
  {
    id: 'avatarMenu',
    label: 'Avatar',
    accentColor: '#EC4899',
    activationTrigger: 'Humanoid, Accessory, or Layered Clothing selection',
    description:
      'Character setup, rig building, accessories, layered clothing, and R6-to-R15 ' +
      'migration tools shown when an Avatar or Humanoid instance is selected.',
    groups: [
      {
        id: 'avatar-setup',
        label: 'Setup',
        actions: [
          {
            id: 'avatarSetupOpenAction',
            label: 'Avatar Setup',
            shortcut: null,
            description: 'Open Avatar Setup to test body scale, animations, and accessories.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'avatarSetupAction',
            viewId: 'avatar_setup',
            uiActionId: 'avatarSetupAction',
            activeStateKey: 'avatarSetup',
          },
          {
            id: 'avatarSettingsOpenAction',
            label: 'Avatar Settings',
            shortcut: null,
            description: 'Configure experience-wide Avatar settings (R15/R6, scale, collisions).',
            status: 'WORKING',
            size: 'large',
            iconKey: 'AvatarSettings',
            uiActionId: 'avatarSettingsAction',
          },
          {
            id: 'avatarPreviewerOpenAction',
            label: 'Avatar Previewer',
            shortcut: null,
            description: 'Preview how the selected character or accessory renders on avatars.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Character',
            uiActionId: 'avatarPreviewerAction',
          },
          {
            id: 'avatarRespawnAction',
            label: 'Respawn',
            shortcut: null,
            description: 'Respawn the player character at a SpawnLocation during Play-Test.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Character',
            uiActionId: 'respawnAction',
            requiresActiveSim: true,
          },
        ],
      },
      {
        id: 'avatar-fitting',
        label: 'Accessories & Clothing',
        actions: [
          {
            id: 'avatarRigBuilderAction',
            label: 'Rig Builder',
            shortcut: null,
            description: 'Insert a standard R15 or R6 reference rig into the scene.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'rigBuilderAction',
            uiActionId: 'rigBuilderAction',
          },
          {
            id: 'avatarCreateAccessoryAction',
            label: 'Accessory Fitting',
            shortcut: null,
            description: 'Insert and fit an Accessory onto the selected character.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'createAccessoryAction',
            uiActionId: 'createAccessoryAction',
          },
          {
            id: 'avatarLayeredClothingAction',
            label: 'Layered Clothing',
            shortcut: null,
            description: 'Open the Layered Clothing cage and WrapLayer fitting tools.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'layeredClothingEditorAction',
            viewId: 'layered_clothing_editor',
            uiActionId: 'layeredClothingEditorAction',
            activeStateKey: 'layeredClothing',
          },
          {
            id: 'avatarR15MigratorAction',
            label: 'R6 to R15',
            shortcut: null,
            description: 'Migrate legacy R6 rigs and scripts to R15 compatibility.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'r15migratorAction',
            viewId: 'r15_migrator',
            uiActionId: 'r15migratorAction',
            activeStateKey: 'r15Migrator',
          },
        ],
      },
    ],
  },
  {
    id: 'physicsMenu',
    label: 'Physics',
    accentColor: '#F97316',
    activationTrigger: 'Constraint, Attachment, Mover, or Joint selection',
    description:
      'Mechanical constraints, welds, attachments, collision groups, and physics ' +
      'diagnostics shown when a physics constraint or joint is selected.',
    groups: [
      {
        id: 'physics-create',
        label: 'Create',
        actions: [
          {
            id: 'physicsCreateAttachmentAction',
            label: 'Attachment',
            shortcut: null,
            description: 'Insert an Attachment point on the selected BasePart.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'createAttachmentAction',
            uiActionId: 'createAttachmentAction',
          },
          {
            id: 'physicsCreateWeldAction',
            label: 'Weld',
            shortcut: null,
            description: 'Create a WeldConstraint joining two BaseParts.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'createWeldAction',
            uiActionId: 'createWeldAction',
          },
          {
            id: 'physicsCreateHingeAction',
            label: 'Hinge',
            shortcut: null,
            description: 'Create a HingeConstraint between two Attachments.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'HingeConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'HingeConstraint' },
          },
          {
            id: 'physicsCreateSpringAction',
            label: 'Spring',
            shortcut: null,
            description: 'Create a SpringConstraint between two Attachments.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'SpringConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'SpringConstraint' },
          },
          {
            id: 'physicsCreateBallSocketAction',
            label: 'BallSocket',
            shortcut: null,
            description: 'Create a BallSocketConstraint between two Attachments.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'BallSocketConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'BallSocketConstraint' },
          },
          {
            id: 'physicsCreateRopeAction',
            label: 'Rope',
            shortcut: null,
            description: 'Create a RopeConstraint between two Attachments.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'RopeConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'RopeConstraint' },
          },
          {
            id: 'physicsCreatePrismaticAction',
            label: 'Prismatic',
            shortcut: null,
            description: 'Create a PrismaticConstraint allowing linear sliding along one axis.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'PrismaticConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'PrismaticConstraint' },
          },
          {
            id: 'physicsCreateCylindricalAction',
            label: 'Cylindrical',
            shortcut: null,
            description: 'Create a CylindricalConstraint combining sliding and rotation.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'CylindricalConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'CylindricalConstraint' },
          },
          {
            id: 'physicsCreateUniversalAction',
            label: 'Universal',
            shortcut: null,
            description: 'Create a UniversalConstraint coupling two perpendicular axes.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'UniversalConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'UniversalConstraint' },
          },
          {
            id: 'physicsCreateRigidAction',
            label: 'Rigid',
            shortcut: null,
            description: 'Create a RigidConstraint linking two Attachments without flexibility.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'RigidConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'RigidConstraint' },
          },
          {
            id: 'physicsCreateRodAction',
            label: 'Rod',
            shortcut: null,
            description: 'Create a RodConstraint maintaining a fixed distance between Attachments.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'RodConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'RodConstraint' },
          },
          {
            id: 'physicsCreateNoCollisionAction',
            label: 'No Collision',
            shortcut: null,
            description: 'Create a NoCollisionConstraint preventing collisions between two parts.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'NoCollisionConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'NoCollisionConstraint' },
          },
          {
            id: 'physicsCreateAlignPositionAction',
            label: 'Align Position',
            shortcut: null,
            description: 'Create an AlignPosition mover constraint.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignPosition',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'AlignPosition' },
          },
          {
            id: 'physicsCreateAlignOrientationAction',
            label: 'Align Orientation',
            shortcut: null,
            description: 'Create an AlignOrientation mover constraint.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AlignOrientation',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'AlignOrientation' },
          },
          {
            id: 'physicsCreateLinearVelocityAction',
            label: 'Linear Velocity',
            shortcut: null,
            description: 'Create a LinearVelocity constraint.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'LinearVelocity',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'LinearVelocity' },
          },
          {
            id: 'physicsCreateAngularVelocityAction',
            label: 'Angular Velocity',
            shortcut: null,
            description: 'Create an AngularVelocity constraint.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'AngularVelocity',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'AngularVelocity' },
          },
          {
            id: 'physicsCreateVectorForceAction',
            label: 'Vector Force',
            shortcut: null,
            description: 'Create a VectorForce constraint applying continuous force.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'VectorForce',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'VectorForce' },
          },
          {
            id: 'physicsCreateTorqueAction',
            label: 'Torque',
            shortcut: null,
            description: 'Create a Torque constraint applying continuous rotational force.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Torque',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'Torque' },
          },
          {
            id: 'physicsCreatePlaneAction',
            label: 'Plane',
            shortcut: null,
            description: 'Create a PlaneConstraint restricting motion to a 2D plane.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'PlaneConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'PlaneConstraint' },
          },
          {
            id: 'physicsCreateTorsionSpringAction',
            label: 'Torsion Spring',
            shortcut: null,
            description: 'Create a TorsionSpringConstraint applying angular spring torque.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'TorsionSpringConstraint',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'TorsionSpringConstraint' },
          },
          {
            id: 'physicsCreateLineForceAction',
            label: 'Line Force',
            shortcut: null,
            description: 'Create a LineForce constraint applying force along the line between two Attachments.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'LineForce',
            uiActionId: 'createConstraintAction',
            commandArgs: { className: 'LineForce' },
          },
        ],
      },
      {
        id: 'physics-visualize',
        label: 'Visualization',
        actions: [
          {
            id: 'physicsShowConstraintDetailsAction',
            label: 'Constraint Details',
            shortcut: null,
            description: 'Toggle 3D gizmos for Constraints and Attachments in the viewport.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'showConstraintDetailsAction',
            uiActionId: 'showConstraintDetailsAction',
            activeStateKey: 'showConstraintDetails',
          },
          {
            id: 'physicsShowWeldsAction',
            label: 'Show Welds',
            shortcut: null,
            description: 'Toggle visual weld lines between joined BaseParts.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'showWeldsAction',
            uiActionId: 'showWeldsAction',
            activeStateKey: 'showWelds',
          },
          {
            id: 'physicsDrawOnTopAction',
            label: 'Draw On Top',
            shortcut: null,
            description: 'Render constraint gizmos on top of world geometry.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Constraint',
            uiActionId: 'constraintDrawOnTopAction',
            activeStateKey: 'constraintDrawOnTop',
          },
          {
            id: 'physicsGizmoScaleAction',
            label: 'Gizmo Scale',
            shortcut: null,
            description: 'Adjust the visual scale of constraint and attachment gizmos.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Scale',
            uiActionId: 'constraintGizmoScaleAction',
          },
          {
            id: 'physicsBoundingBoxesAction',
            label: 'Bounding Boxes',
            shortcut: null,
            description: 'Toggle physics collision bounding-box overlays in the viewport.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleWireframeRenderingAction',
            uiActionId: 'toggleBoundingBoxesAction',
            activeStateKey: 'boundingBoxes',
          },
        ],
      },
      {
        id: 'physics-behavior',
        label: 'Behavior & Diagnostics',
        actions: [
          {
            id: 'physicsDraggerModeAction',
            label: 'Dragger Mode',
            shortcut: null,
            description: 'Switch between Geometric and Physical dragger solver modes.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'draggerMode',
            uiActionId: 'draggerMode',
          },
          {
            id: 'physicsAnchorAction',
            label: 'Anchor',
            shortcut: 'Alt+A',
            description: 'Toggle Anchored state on selected BaseParts.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'anchorAction',
            uiActionId: 'anchorAction',
            activeStateKey: 'anchored',
            minSelectionCount: 1,
          },
          {
            id: 'physicsToggleCollisionsAction',
            label: 'Collisions',
            shortcut: null,
            description: 'Toggle part collision checks during dragger transforms.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'toggleCollisionCheckAction',
            uiActionId: 'toggleCollisionCheckAction',
            activeStateKey: 'collisions',
          },
          {
            id: 'physicsToggleJoinSurfacesAction',
            label: 'Join Surfaces',
            shortcut: null,
            description: 'Toggle automatic surface weld creation when moving parts.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'Weld',
            uiActionId: 'toggleJointCreationAction',
            activeStateKey: 'joinSurfaces',
          },
          {
            id: 'physicsCollisionGroupsAction',
            label: 'Collision Groups',
            shortcut: null,
            description: 'Open the Collision Groups editor to configure physics filtering.',
            status: 'WORKING',
            size: 'large',
            iconKey: 'collisionGroupsEditorAction',
            uiActionId: 'collisionGroupsEditorAction',
          },
          {
            id: 'physicsStatsAction',
            label: 'Physics Stats',
            shortcut: null,
            description: 'Toggle real-time physics solver and contact diagnostics.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'testPhysicsStatsAction',
            uiActionId: 'testPhysicsStatsAction',
            activeStateKey: 'physicsStats',
          },
          {
            id: 'physicsStepForwardAction',
            label: 'Step Forward',
            shortcut: null,
            description: 'Advance physics and simulation by one frame while paused.',
            status: 'WORKING',
            size: 'small',
            iconKey: 'StepForward',
            uiActionId: 'simulationStepForwardAction',
            requiresPausedSim: true,
          },
        ],
      },
    ],
  },
];

/**
 * Pure helper returning the contextual ribbon tabs that should be visible
 * for the given editor/selection context, preserving registry order.
 */
export function getActiveContextualTabs(
  ctx: StudioContextualTabContext = {}
): StudioContextualTabDef[] {
  const selectedClasses = collectSelectedClasses(ctx);
  const childClasses = collectSelectedChildClasses(ctx);
  const active: StudioContextualTabDef[] = [];
  for (const tab of STUDIO_CONTEXTUAL_TABS) {
    if (tab.id === 'UI' && selectedClasses.some((c) => isGuiObjectClass(c))) {
      active.push(tab);
    } else if (tab.id === 'scriptMenu' && Boolean(ctx.activeScriptTab)) {
      active.push(tab);
    } else if (tab.id === 'diffMenu' && Boolean(ctx.diffMode)) {
      active.push(tab);
    } else if (
      tab.id === 'terrainMenu' &&
      (Boolean(ctx.terrainEditorOpen) || selectedClasses.some((c) => isTerrainClass(c)))
    ) {
      active.push(tab);
    } else if (
      tab.id === 'animationMenu' &&
      (Boolean(ctx.animationEditorOpen) ||
        selectedClasses.some((c) => isAnimationClass(c)) ||
        childClasses.some((c) => isAnimationClass(c)))
    ) {
      active.push(tab);
    } else if (
      tab.id === 'avatarMenu' &&
      (Boolean(ctx.avatarPreviewOpen) ||
        selectedClasses.some((c) => isAvatarClass(c)) ||
        childClasses.some((c) => isAvatarClass(c)))
    ) {
      active.push(tab);
    } else if (
      tab.id === 'physicsMenu' &&
      (Boolean(ctx.physicsModeActive) || selectedClasses.some((c) => isPhysicsClass(c)))
    ) {
      active.push(tab);
    }
  }
  return active;
}

/**
 * Lookup map from contextual tab ID to its declarative definition.
 */
export const CONTEXTUAL_TAB_BY_ID: ReadonlyMap<
  StudioContextualTabId,
  StudioContextualTabDef
> = new Map(STUDIO_CONTEXTUAL_TABS.map((tab) => [tab.id, tab]));

const CONTEXTUAL_ACTION_BY_ID: ReadonlyMap<string, StudioContextualTabAction> = new Map(
  STUDIO_CONTEXTUAL_TABS.flatMap((tab) =>
    tab.groups.flatMap((grp) => grp.actions.map((act) => [act.id, act] as const))
  )
);

const CONTEXTUAL_TAB_BY_ACTION_ID: ReadonlyMap<string, StudioContextualTabDef> = new Map(
  STUDIO_CONTEXTUAL_TABS.flatMap((tab) =>
    tab.groups.flatMap((grp) => grp.actions.map((act) => [act.id, tab] as const))
  )
);

const CONTEXTUAL_ACTIONS_BY_COMMAND: ReadonlyMap<string, readonly StudioContextualTabAction[]> =
  (() => {
    const map = new Map<string, StudioContextualTabAction[]>();
    for (const tab of STUDIO_CONTEXTUAL_TABS) {
      for (const grp of tab.groups) {
        for (const act of grp.actions) {
          if (!act.uiActionId) continue;
          let list = map.get(act.uiActionId);
          if (!list) {
            list = [];
            map.set(act.uiActionId, list);
          }
          list.push(act);
        }
      }
    }
    return map;
  })();

const AUTO_ACTIVATION_PRIORITY: readonly StudioContextualTabId[] = [
  'diffMenu',
  'scriptMenu',
  'UI',
  'terrainMenu',
  'animationMenu',
  'avatarMenu',
  'physicsMenu',
];

const CONTEXTUAL_TAB_ALIAS_MAP: Readonly<Record<string, StudioContextualTabId>> = {
  ui: 'UI',
  uimenu: 'UI',
  script: 'scriptMenu',
  scriptmenu: 'scriptMenu',
  diff: 'diffMenu',
  diffmenu: 'diffMenu',
  terrain: 'terrainMenu',
  terrainmenu: 'terrainMenu',
  animation: 'animationMenu',
  animationmenu: 'animationMenu',
  avatar: 'avatarMenu',
  avatarmenu: 'avatarMenu',
  physics: 'physicsMenu',
  physicsmenu: 'physicsMenu',
};

/**
 * Type guard checking whether `value` is a canonical `StudioContextualTabId`.
 */
export function isContextualTabId(value: unknown): value is StudioContextualTabId {
  return typeof value === 'string' && CONTEXTUAL_TAB_BY_ID.has(value as StudioContextualTabId);
}

/**
 * Normalizes a canonical contextual tab ID or short alias (such as `studio-ribbon.ts`
 * lowercase IDs `'ui'`, `'script'`, `'terrain'`, `'animation'`, `'avatar'`, `'physics'`)
 * into a canonical `StudioContextualTabId`, or `null` if unknown.
 */
export function normalizeContextualTabId(
  id?: StudioContextualTabId | string | null
): StudioContextualTabId | null {
  if (!id) return null;
  if (CONTEXTUAL_TAB_BY_ID.has(id as StudioContextualTabId)) {
    return id as StudioContextualTabId;
  }
  const normalized = String(id).trim().toLowerCase();
  return CONTEXTUAL_TAB_ALIAS_MAP[normalized] ?? null;
}

/**
 * Pure lookup helper returning a contextual tab definition by canonical ID or alias.
 */
export function getContextualTabById(
  id?: StudioContextualTabId | string | null
): StudioContextualTabDef | undefined {
  const canonical = normalizeContextualTabId(id);
  return canonical ? CONTEXTUAL_TAB_BY_ID.get(canonical) : undefined;
}

/**
 * Pure predicate returning whether a specific contextual tab (by canonical ID or alias)
 * is eligible to be shown for the given context.
 */
export function isContextualTabEligible(
  id: StudioContextualTabId | string,
  ctx: StudioContextualTabContext = {}
): boolean {
  const canonical = normalizeContextualTabId(id);
  if (!canonical) return false;
  return getActiveContextualTabs(ctx).some((tab) => tab.id === canonical);
}

/**
 * Pure lookup helper returning a contextual tab action descriptor by action ID.
 */
export function getContextualTabActionById(
  actionId?: string | null
): StudioContextualTabAction | undefined {
  if (!actionId) return undefined;
  return CONTEXTUAL_ACTION_BY_ID.get(actionId);
}

/**
 * Pure lookup helper returning the owning contextual tab definition for a given action ID.
 */
export function getContextualTabForAction(
  actionId?: string | null
): StudioContextualTabDef | undefined {
  if (!actionId) return undefined;
  return CONTEXTUAL_TAB_BY_ACTION_ID.get(actionId);
}

const CONTEXTUAL_TABS_BY_VIEW_ID: ReadonlyMap<string, readonly StudioContextualTabDef[]> =
  (() => {
    const map = new Map<string, StudioContextualTabDef[]>();
    for (const tab of STUDIO_CONTEXTUAL_TABS) {
      const seenForTab = new Set<string>();
      for (const grp of tab.groups) {
        for (const act of grp.actions) {
          if (!act.viewId || seenForTab.has(act.viewId)) continue;
          seenForTab.add(act.viewId);
          let list = map.get(act.viewId);
          if (!list) {
            list = [];
            map.set(act.viewId, list);
          }
          list.push(tab);
        }
      }
    }
    return map;
  })();

const CONTEXTUAL_ACTIONS_BY_VIEW_ID: ReadonlyMap<string, readonly StudioContextualTabAction[]> =
  (() => {
    const map = new Map<string, StudioContextualTabAction[]>();
    for (const tab of STUDIO_CONTEXTUAL_TABS) {
      for (const grp of tab.groups) {
        for (const act of grp.actions) {
          if (!act.viewId) continue;
          let list = map.get(act.viewId);
          if (!list) {
            list = [];
            map.set(act.viewId, list);
          }
          list.push(act);
        }
      }
    }
    return map;
  })();

/**
 * Reverse lookup returning contextual tabs that expose actions bound to a given
 * `studio-views.ts` dock/panel `viewId`.
 */
export function findContextualTabsByViewId(
  viewId?: string | null
): readonly StudioContextualTabDef[] {
  if (!viewId) return [];
  return CONTEXTUAL_TABS_BY_VIEW_ID.get(viewId) ?? [];
}

/**
 * Reverse lookup returning all contextual tab actions bound to a given
 * `studio-views.ts` dock/panel `viewId`.
 */
export function findContextualActionsByViewId(
  viewId?: string | null
): readonly StudioContextualTabAction[] {
  if (!viewId) return [];
  return CONTEXTUAL_ACTIONS_BY_VIEW_ID.get(viewId) ?? [];
}

/**
 * Reverse lookup returning all contextual tab actions bound to a given
 * `studio-runtime.ts` command ID (`uiActionId`).
 */
export function findContextualActionsByCommand(
  commandId?: string | null
): readonly StudioContextualTabAction[] {
  if (!commandId) return [];
  return CONTEXTUAL_ACTIONS_BY_COMMAND.get(commandId) ?? [];
}

/**
 * Finds the exact contextual tab action matching a `studio-runtime.ts` command ID
 * and optional `commandArgs` (e.g. `('InsertObject', { className: 'TextBox' })` or
 * `('createConstraintAction', { className: 'HingeConstraint' })`).
 */
export function findContextualActionByCommand(
  commandId?: string | null,
  args?: Record<string, unknown> | null
): StudioContextualTabAction | undefined {
  const candidates = findContextualActionsByCommand(commandId);
  if (candidates.length === 0) return undefined;
  if (!args || Object.keys(args).length === 0) {
    return candidates.find((a) => !a.commandArgs) ?? candidates[0];
  }
  const argEntries = Object.entries(args);
  return candidates.find((a) => {
    if (!a.commandArgs) return false;
    return argEntries.every(([k, v]) => a.commandArgs?.[k] === v);
  });
}

/**
 * Returns active contextual tabs for `ctx`, optionally excluding tabs whose
 * label or ID duplicates an already-permanent NextGen ribbon tab (case-insensitive).
 */
export function getVisibleContextualTabs(
  ctx: StudioContextualTabContext = {},
  permanentTabLabels?: readonly string[] | null
): StudioContextualTabDef[] {
  const active = getActiveContextualTabs(ctx);
  if (!permanentTabLabels || permanentTabLabels.length === 0) {
    return active;
  }
  const permLower = new Set(
    permanentTabLabels.map((name) => String(name).trim().toLowerCase()).filter(Boolean)
  );
  return active.filter(
    (tab) =>
      !permLower.has(tab.label.trim().toLowerCase()) &&
      !permLower.has(tab.id.trim().toLowerCase())
  );
}

/**
 * Formats a Studio 0.751 tooltip string for a contextual ribbon action, including
 * its shortcut when bound and capability-gating reason when unavailable.
 */
export function formatContextualActionTooltip(
  action: StudioContextualTabAction,
  state?: StudioContextualTabRuntimeState
): string {
  const heading = action.shortcut ? `${action.label} (${action.shortcut})` : action.label;
  const base = action.description ? `${heading} - ${action.description}` : heading;
  if (
    action.status === 'CAPABILITY-GATED' &&
    action.gatedReason &&
    !hasCapability(state?.capabilities, action.requiredCapability)
  ) {
    return `${base} [Unavailable: ${action.gatedReason}]`;
  }
  return base;
}

/**
 * Returns the deduplicated list of all `uiActionId` command strings referenced
 * by `STUDIO_CONTEXTUAL_TABS`.
 */
export function getContextualTabCommandIds(): string[] {
  const ids = new Set<string>();
  for (const tab of STUDIO_CONTEXTUAL_TABS) {
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        if (act.uiActionId) ids.add(act.uiActionId);
      }
    }
  }
  return Array.from(ids);
}

/**
 * Returns the primary contextual tab ID associated with a Roblox Instance class
 * name, or `null` when no contextual tab applies.
 */
export function findContextualTabForClass(
  className?: string | null
): StudioContextualTabId | null {
  if (!className) return null;
  if (isGuiObjectClass(className)) return 'UI';
  if (isTerrainClass(className)) return 'terrainMenu';
  if (isAnimationClass(className)) return 'animationMenu';
  if (isAvatarClass(className)) return 'avatarMenu';
  if (isPhysicsClass(className)) return 'physicsMenu';
  return null;
}

/**
 * Returns the highest-priority contextual tab ID for a multi-class selection
 * (optionally considering immediate child class names, e.g. `Humanoid` inside a
 * selected `Model`), or `null` when no contextual tab applies.
 */
export function findContextualTabForSelection(
  classNames?: readonly (string | null | undefined)[] | null,
  childClassNames?: readonly (string | null | undefined)[] | null
): StudioContextualTabId | null {
  const tabs = getActiveContextualTabs({
    selectedClassNames: classNames,
    selectedChildClassNames: childClassNames,
  });
  if (tabs.length === 0) return null;
  const tabIds = new Set(tabs.map((t) => t.id));
  for (const id of AUTO_ACTIVATION_PRIORITY) {
    if (tabIds.has(id)) return id;
  }
  return tabs[0].id;
}

/**
 * Pure predicate returning whether `action` represents a toggleable button
 * (either backed by an `activeStateKey` toggle or a dock `viewId`).
 */
export function isContextualActionToggle(
  action?: StudioContextualTabAction | null
): boolean {
  if (!action) return false;
  return Boolean(action.activeStateKey || action.viewId);
}

/**
 * Pure state-transition helper for Studio 0.751 contextual ribbon auto-activation
 * on selection or active-document changes.
 *
 * - Entering `diffMode` auto-activates `diffMenu`.
 * - Switching to a ScriptEditor document tab auto-activates `scriptMenu`.
 * - Selecting an Instance or opening a contextual editor that introduces a newly
 *   eligible contextual tab auto-activates the highest-priority newly eligible tab.
 * - Preserves `currentActiveTabId` when it remains eligible and no higher-priority
 *   context transition occurred.
 * - Falls back to `scriptMenu` when exiting `diffMode` on an active script tab,
 *   or `null` (primary ribbon tab) when the active contextual tab is no longer valid.
 */
export function resolveAutoActiveContextualTab(
  prevCtx: StudioContextualTabContext = {},
  nextCtx: StudioContextualTabContext = {},
  currentActiveTabId: StudioContextualTabId | null = null,
  permanentTabLabels?: readonly string[] | null
): StudioContextualTabId | null {
  const prevIds = new Set(
    getVisibleContextualTabs(prevCtx, permanentTabLabels).map((t) => t.id)
  );
  const nextIds = new Set(
    getVisibleContextualTabs(nextCtx, permanentTabLabels).map((t) => t.id)
  );

  if (!prevCtx.diffMode && nextCtx.diffMode && nextIds.has('diffMenu')) {
    return 'diffMenu';
  }

  const prevScript = prevCtx.activeScriptTab ?? null;
  const nextScript = nextCtx.activeScriptTab ?? null;
  if (Boolean(nextScript) && nextScript !== prevScript && nextIds.has('scriptMenu')) {
    return 'scriptMenu';
  }

  for (const id of AUTO_ACTIVATION_PRIORITY) {
    if (nextIds.has(id) && !prevIds.has(id)) {
      return id;
    }
  }

  if (currentActiveTabId && nextIds.has(currentActiveTabId)) {
    return currentActiveTabId;
  }

  if (prevCtx.diffMode && !nextCtx.diffMode && nextIds.has('scriptMenu')) {
    return 'scriptMenu';
  }

  return null;
}

export interface StudioContextualTabTrackerOptions {
  /** Optional permanent ribbon tab labels excluded from contextual tab activation. */
  permanentTabLabels?: readonly string[] | null;
  /** Optional initial context snapshot. */
  initialContext?: StudioContextualTabContext;
}

export interface StudioContextualTabTrackerSnapshot {
  activeTabId: StudioContextualTabId | null;
  visibleTabs: StudioContextualTabDef[];
  changed: boolean;
}

export interface StudioContextualTabTracker {
  /** Advances selection/active-doc context and returns the updated contextual tab state. */
  update(nextCtx: StudioContextualTabContext): StudioContextualTabTrackerSnapshot;
  /** Manually selects an eligible contextual tab (by ID or alias), or `null` to return to primary tabs. */
  selectTab(id: StudioContextualTabId | string | null): StudioContextualTabId | null;
  /** Returns the currently active contextual tab ID, or `null`. */
  getActiveTabId(): StudioContextualTabId | null;
  /** Returns the currently visible contextual tabs. */
  getVisibleTabs(): StudioContextualTabDef[];
  /** Resets tracked context and active contextual tab to empty defaults. */
  reset(): void;
}

/**
 * Creates a pure, zero-DOM state tracker that manages Studio 0.751 contextual
 * ribbon auto-activation on selection/active-doc changes while preserving
 * manual tab selection until a new contextual trigger occurs.
 */
export function createContextualTabStateTracker(
  options: StudioContextualTabTrackerOptions = {}
): StudioContextualTabTracker {
  const permanentTabLabels = Array.isArray(options.permanentTabLabels)
    ? [...options.permanentTabLabels]
    : null;
  let prevCtx: StudioContextualTabContext = options.initialContext
    ? {
        ...options.initialContext,
        selectedClassNames: Array.isArray(options.initialContext.selectedClassNames)
          ? [...options.initialContext.selectedClassNames]
          : options.initialContext.selectedClassNames,
        selectedChildClassNames: Array.isArray(options.initialContext.selectedChildClassNames)
          ? [...options.initialContext.selectedChildClassNames]
          : options.initialContext.selectedChildClassNames,
      }
    : {};
  let visibleTabs: StudioContextualTabDef[] = getVisibleContextualTabs(
    prevCtx,
    permanentTabLabels
  );
  let activeTabId: StudioContextualTabId | null = resolveAutoActiveContextualTab(
    {},
    prevCtx,
    null,
    permanentTabLabels
  );

  return {
    update(nextCtx: StudioContextualTabContext = {}): StudioContextualTabTrackerSnapshot {
      const prevActive = activeTabId;
      const prevVisibleKey = visibleTabs.map((t) => t.id).join(',');
      visibleTabs = getVisibleContextualTabs(nextCtx, permanentTabLabels);
      activeTabId = resolveAutoActiveContextualTab(
        prevCtx,
        nextCtx,
        activeTabId,
        permanentTabLabels
      );
      prevCtx = {
        ...nextCtx,
        selectedClassNames: Array.isArray(nextCtx.selectedClassNames)
          ? [...nextCtx.selectedClassNames]
          : nextCtx.selectedClassNames,
        selectedChildClassNames: Array.isArray(nextCtx.selectedChildClassNames)
          ? [...nextCtx.selectedChildClassNames]
          : nextCtx.selectedChildClassNames,
      };
      const nextVisibleKey = visibleTabs.map((t) => t.id).join(',');
      return {
        activeTabId,
        visibleTabs: [...visibleTabs],
        changed: prevActive !== activeTabId || prevVisibleKey !== nextVisibleKey,
      };
    },
    selectTab(id: StudioContextualTabId | string | null): StudioContextualTabId | null {
      if (id === null) {
        activeTabId = null;
        return null;
      }
      const canonical = normalizeContextualTabId(id);
      if (canonical && visibleTabs.some((t) => t.id === canonical)) {
        activeTabId = canonical;
      }
      return activeTabId;
    },
    getActiveTabId(): StudioContextualTabId | null {
      return activeTabId;
    },
    getVisibleTabs(): StudioContextualTabDef[] {
      return [...visibleTabs];
    },
    reset(): void {
      prevCtx = {};
      visibleTabs = [];
      activeTabId = null;
    },
  };
}

function hasCapability(
  caps: ReadonlySet<string> | readonly string[] | undefined,
  required?: string
): boolean {
  if (!required || !caps) return false;
  if (caps instanceof Set) return caps.has(required);
  return Array.isArray(caps) && caps.includes(required);
}

/**
 * Pure helper evaluating whether a contextual tab button should render in its
 * pressed/active state for the given runtime state.
 */
export function isContextualActionActive(
  action: StudioContextualTabAction,
  state: StudioContextualTabRuntimeState = {}
): boolean {
  if (action.activeStateKey && state.toggles && action.activeStateKey in state.toggles) {
    return Boolean(state.toggles[action.activeStateKey]);
  }
  if (action.viewId && state.docks && action.viewId in state.docks) {
    return Boolean(state.docks[action.viewId]);
  }
  if (action.activeStateKey && state.docks && action.activeStateKey in state.docks) {
    return Boolean(state.docks[action.activeStateKey]);
  }
  return false;
}

/**
 * Pure helper evaluating whether a contextual tab button should render disabled
 * for the given runtime state (capability gating, paused-sim stepping, active
 * script requirement, or minimum selection count).
 */
export function isContextualActionDisabled(
  action: StudioContextualTabAction,
  state: StudioContextualTabRuntimeState = {}
): boolean {
  if (action.status === 'CAPABILITY-GATED') {
    if (!hasCapability(state.capabilities, action.requiredCapability)) {
      return true;
    }
  }
  if (action.requiresPausedSim && state.playState !== 'paused') {
    return true;
  }
  if (action.requiresRunningSim && state.playState !== 'playing') {
    return true;
  }
  if (action.requiresActiveSim && state.playState !== 'playing' && state.playState !== 'paused') {
    return true;
  }
  if (action.requiresActiveScript && state.hasActiveScript === false) {
    return true;
  }
  if (action.requiresDiffMode && state.diffMode === false) {
    return true;
  }
  if (
    typeof action.minSelectionCount === 'number' &&
    typeof state.selectionCount === 'number' &&
    state.selectionCount < action.minSelectionCount
  ) {
    return true;
  }
  if (!action.uiActionId) {
    return true;
  }
  return false;
}

export type StudioContextualDispatchBlockedReason =
  | 'not-found'
  | 'capability-gated'
  | 'requires-paused-sim'
  | 'requires-running-sim'
  | 'requires-active-sim'
  | 'requires-active-script'
  | 'requires-diff-mode'
  | 'min-selection'
  | 'no-command';

export type StudioContextualActionDispatchResult =
  | {
      ok: true;
      commandId: string;
      args?: Record<string, unknown>;
      viewId?: string;
      action: StudioContextualTabAction;
    }
  | {
      ok: false;
      reason: StudioContextualDispatchBlockedReason;
      message: string;
      action?: StudioContextualTabAction;
    };

/**
 * Pure dispatch resolver for contextual ribbon actions. Validates runtime
 * eligibility and returns either the exact `studio-runtime.ts` command payload
 * (`commandId`, optional `args`, optional `viewId`) or a structured blocked
 * reason with a user-facing status message.
 */
export function resolveContextualActionDispatch(
  actionOrId: StudioContextualTabAction | string | null | undefined,
  state: StudioContextualTabRuntimeState = {}
): StudioContextualActionDispatchResult {
  const action =
    typeof actionOrId === 'string'
      ? getContextualTabActionById(actionOrId)
      : actionOrId ?? undefined;
  if (!action) {
    return {
      ok: false,
      reason: 'not-found',
      message: 'Unknown contextual ribbon action.',
    };
  }
  if (action.status === 'CAPABILITY-GATED' && !hasCapability(state.capabilities, action.requiredCapability)) {
    return {
      ok: false,
      reason: 'capability-gated',
      message: action.gatedReason || `${action.label} requires capability "${action.requiredCapability ?? 'unknown'}".`,
      action,
    };
  }
  if (action.requiresPausedSim && state.playState !== 'paused') {
    return {
      ok: false,
      reason: 'requires-paused-sim',
      message: `Pause simulation before using ${action.label}.`,
      action,
    };
  }
  if (action.requiresRunningSim && state.playState !== 'playing') {
    return {
      ok: false,
      reason: 'requires-running-sim',
      message: `Start simulation before using ${action.label}.`,
      action,
    };
  }
  if (action.requiresActiveSim && state.playState !== 'playing' && state.playState !== 'paused') {
    return {
      ok: false,
      reason: 'requires-active-sim',
      message: `Start Play-Test before using ${action.label}.`,
      action,
    };
  }
  if (action.requiresActiveScript && state.hasActiveScript === false) {
    return {
      ok: false,
      reason: 'requires-active-script',
      message: `Open a Script tab before using ${action.label}.`,
      action,
    };
  }
  if (action.requiresDiffMode && state.diffMode === false) {
    return {
      ok: false,
      reason: 'requires-diff-mode',
      message: `Open a Script diff view before using ${action.label}.`,
      action,
    };
  }
  if (
    typeof action.minSelectionCount === 'number' &&
    typeof state.selectionCount === 'number' &&
    state.selectionCount < action.minSelectionCount
  ) {
    const noun = action.minSelectionCount === 1 ? 'instance' : 'instances';
    return {
      ok: false,
      reason: 'min-selection',
      message: `Select at least ${action.minSelectionCount} ${noun} to use ${action.label}.`,
      action,
    };
  }
  if (!action.uiActionId) {
    return {
      ok: false,
      reason: 'no-command',
      message: `${action.label} has no bound runtime command.`,
      action,
    };
  }
  return {
    ok: true,
    commandId: action.uiActionId,
    args: action.commandArgs ? { ...action.commandArgs } : undefined,
    viewId: action.viewId,
    action,
  };
}

export interface StudioContextualTabRenderAction {
  id: string;
  label: string;
  commandId: string | null;
  args?: Record<string, unknown>;
  viewId?: string;
  iconKey?: string;
  size: StudioContextualTabButtonSize;
  shortcut: string | null;
  tooltip: string;
  isToggle: boolean;
  active: boolean;
  disabled: boolean;
  ariaPressed: 'true' | 'false' | null;
  ariaDisabled: 'true' | 'false';
  blockedReason: StudioContextualDispatchBlockedReason | null;
  action: StudioContextualTabAction;
}

export interface StudioContextualTabRenderGroup {
  id: string;
  label: string;
  actions: StudioContextualTabRenderAction[];
}

export interface StudioContextualTabRenderModel {
  id: StudioContextualTabId;
  label: string;
  accentColor: string;
  activationTrigger: string;
  description: string;
  groups: StudioContextualTabRenderGroup[];
}

export function getContextualTabActionRenderState(
  actionOrId: StudioContextualTabAction | string | null | undefined,
  state: StudioContextualTabRuntimeState = {}
): StudioContextualTabRenderAction | null {
  const act =
    typeof actionOrId === 'string'
      ? getContextualTabActionById(actionOrId)
      : actionOrId ?? undefined;
  if (!act) return null;
  const dispatch = resolveContextualActionDispatch(act, state);
  const toggle = isContextualActionToggle(act);
  const active = isContextualActionActive(act, state);
  const disabled = !dispatch.ok;
  return {
    id: act.id,
    label: act.label,
    commandId: act.uiActionId ?? null,
    args: act.commandArgs ? { ...act.commandArgs } : undefined,
    viewId: act.viewId,
    iconKey: act.iconKey,
    size: act.size ?? 'small',
    shortcut: act.shortcut,
    tooltip: formatContextualActionTooltip(act, state),
    isToggle: toggle,
    active,
    disabled,
    ariaPressed: toggle ? (active ? 'true' : 'false') : null,
    ariaDisabled: disabled ? 'true' : 'false',
    blockedReason: dispatch.ok ? null : dispatch.reason,
    action: act,
  };
}

/**
 * Builds a complete, pure render view-model for a contextual tab (by definition,
 * canonical ID, or alias) with precomputed `active`, `disabled`, `blockedReason`,
 * `tooltip`, `commandId`, `args`, `iconKey`, and `size` for each button.
 */
export function getContextualTabRenderModel(
  tabOrId: StudioContextualTabDef | StudioContextualTabId | string | null | undefined,
  state: StudioContextualTabRuntimeState = {}
): StudioContextualTabRenderModel | null {
  const tab =
    typeof tabOrId === 'string'
      ? getContextualTabById(tabOrId)
      : tabOrId ?? undefined;
  if (!tab) return null;

  return {
    id: tab.id,
    label: tab.label,
    accentColor: tab.accentColor,
    activationTrigger: tab.activationTrigger,
    description: tab.description,
    groups: tab.groups.map((grp) => ({
      id: grp.id,
      label: grp.label,
      actions: grp.actions.map(
        (act) => getContextualTabActionRenderState(act, state) as StudioContextualTabRenderAction
      ),
    })),
  };
}

/**
 * Lists all contextual ribbon actions bound to live Play-Test simulation state
 * (`requiresPausedSim`, `requiresRunningSim`, or `requiresActiveSim`), optionally
 * filtered to actions currently enabled for the given `playState`.
 */
export function getContextualPlayTestActions(
  playState?: StudioContextualTabRuntimeState['playState']
): StudioContextualTabAction[] {
  const out: StudioContextualTabAction[] = [];
  for (const tab of STUDIO_CONTEXTUAL_TABS) {
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        if (!act.requiresPausedSim && !act.requiresRunningSim && !act.requiresActiveSim) {
          continue;
        }
        if (playState !== undefined && isContextualActionDisabled(act, { playState })) {
          continue;
        }
        out.push(act);
      }
    }
  }
  return out;
}

/**
 * Convenience helper returning ready-to-render view-models for all contextual
 * tabs visible for `ctx` (optionally excluding `permanentTabLabels`).
 */
export function getActiveContextualTabRenderModels(
  ctx: StudioContextualTabContext = {},
  state: StudioContextualTabRuntimeState = {},
  permanentTabLabels?: readonly string[] | null
): StudioContextualTabRenderModel[] {
  const models: StudioContextualTabRenderModel[] = [];
  for (const tab of getVisibleContextualTabs(ctx, permanentTabLabels)) {
    const model = getContextualTabRenderModel(tab, state);
    if (model) models.push(model);
  }
  return models;
}

export interface StudioContextualShortcutBinding {
  tabId: StudioContextualTabId;
  actionId: string;
  label: string;
  commandId: string | null;
  shortcut: string;
  normalized: string;
}

/**
 * Lists all keyboard shortcut bindings declared by a specific contextual tab
 * (by definition, canonical ID, or alias) or across all contextual tabs when omitted.
 */
export function getContextualTabShortcuts(
  tabOrId?: StudioContextualTabDef | StudioContextualTabId | string | null
): StudioContextualShortcutBinding[] {
  const tabs: readonly StudioContextualTabDef[] = tabOrId
    ? (() => {
        const resolved =
          typeof tabOrId === 'string' ? getContextualTabById(tabOrId) : tabOrId;
        return resolved ? [resolved] : [];
      })()
    : STUDIO_CONTEXTUAL_TABS;

  const bindings: StudioContextualShortcutBinding[] = [];
  for (const tab of tabs) {
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        if (!act.shortcut) continue;
        bindings.push({
          tabId: tab.id,
          actionId: act.id,
          label: act.label,
          commandId: act.uiActionId ?? null,
          shortcut: act.shortcut,
          normalized: normalizeContextualShortcut(act.shortcut),
        });
      }
    }
  }
  return bindings;
}

export interface StudioContextualKeyboardEventLike {
  key?: string;
  ctrlKey?: boolean;
  metaKey?: boolean;
  altKey?: boolean;
  shiftKey?: boolean;
  isComposing?: boolean;
  keyCode?: number;
}

const BARE_MODIFIER_KEYS: ReadonlySet<string> = new Set([
  'control',
  'shift',
  'alt',
  'meta',
  'os',
  'dead',
  'process',
  'unidentified',
]);

/**
 * Converts a DOM `KeyboardEvent`-like object into a canonical contextual shortcut
 * string (e.g. `'Ctrl+Shift+F'`, `'Alt+Z'`, `'F11'`), returning `''` during IME
 * composition (`isComposing || keyCode === 229`) or for bare modifier keypresses.
 */
export function formatKeyboardEventShortcut(
  ev?: StudioContextualKeyboardEventLike | null
): string {
  if (!ev || ev.isComposing || ev.keyCode === 229) return '';
  const rawKey = typeof ev.key === 'string' ? ev.key.trim() : '';
  if (!rawKey || BARE_MODIFIER_KEYS.has(rawKey.toLowerCase())) return '';

  const parts: string[] = [];
  if (ev.ctrlKey || ev.metaKey) parts.push('Ctrl');
  if (ev.altKey) parts.push('Alt');
  if (ev.shiftKey) parts.push('Shift');
  parts.push(rawKey === '+' ? 'Plus' : rawKey);
  return normalizeContextualShortcut(parts.join('+'));
}

/**
 * Normalizes a keyboard shortcut string into canonical `Ctrl+Alt+Shift+Key` form
 * (mapping `Cmd`/`Command`/`Meta` -> `Ctrl` and `Esc` -> `Escape`).
 */
export function normalizeContextualShortcut(shortcut?: string | null): string {
  if (!shortcut) return '';
  const trimmed = String(shortcut).trim();
  if (!trimmed) return '';
  const trailingPlus = trimmed === '+' || trimmed.endsWith('++');
  const rawParts = (trailingPlus ? trimmed.slice(0, -1) : trimmed)
    .split('+')
    .map((p) => p.trim())
    .filter(Boolean);
  if (trailingPlus) rawParts.push('+');
  if (rawParts.length === 0) return '';

  let hasCtrl = false;
  let hasAlt = false;
  let hasShift = false;
  let key = '';

  for (const raw of rawParts) {
    const lower = raw.toLowerCase();
    if (lower === 'ctrl' || lower === 'control' || lower === 'cmd' || lower === 'command' || lower === 'meta') {
      hasCtrl = true;
    } else if (lower === 'alt' || lower === 'option' || lower === 'opt') {
      hasAlt = true;
    } else if (lower === 'shift') {
      hasShift = true;
    } else if (lower === 'esc' || lower === 'escape') {
      key = 'Escape';
    } else if (lower === 'left' || lower === 'arrowleft') {
      key = 'Left';
    } else if (lower === 'right' || lower === 'arrowright') {
      key = 'Right';
    } else if (lower === 'tab') {
      key = 'Tab';
    } else if (lower === 'plus') {
      key = '+';
    } else if (/^f\d{1,2}$/i.test(raw)) {
      key = raw.toUpperCase();
    } else if (raw.length === 1) {
      key = raw.toUpperCase();
    } else {
      key = raw;
    }
  }

  if (!key) return '';
  const out: string[] = [];
  if (hasCtrl) out.push('Ctrl');
  if (hasAlt) out.push('Alt');
  if (hasShift) out.push('Shift');
  out.push(key);
  return out.join('+');
}

/**
 * Resolves the highest-priority eligible contextual tab action bound to `shortcut`
 * for the given context and runtime state (respecting `AUTO_ACTIVATION_PRIORITY`
 * so `diffMenu` takes precedence over `scriptMenu` for shared bindings like `Alt+Z`).
 */
export function findContextualActionByShortcut(
  shortcut: string,
  ctx?: StudioContextualTabContext,
  state?: StudioContextualTabRuntimeState
): StudioContextualTabAction | null {
  const target = normalizeContextualShortcut(shortcut);
  if (!target) return null;

  const tabs = ctx ? getActiveContextualTabs(ctx) : [...STUDIO_CONTEXTUAL_TABS];
  const orderedTabs = [...tabs].sort(
    (a, b) =>
      AUTO_ACTIVATION_PRIORITY.indexOf(a.id) - AUTO_ACTIVATION_PRIORITY.indexOf(b.id)
  );

  for (const tab of orderedTabs) {
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        if (!act.shortcut) continue;
        if (normalizeContextualShortcut(act.shortcut) !== target) continue;
        if (state && isContextualActionDisabled(act, state)) continue;
        return act;
      }
    }
  }
  return null;
}

/**
 * Convenience helper that converts an IME-safe `KeyboardEvent`-like object into
 * a normalized shortcut and resolves the highest-priority eligible contextual
 * tab action for `ctx` and `state`.
 */
export function findContextualActionByKeyboardEvent(
  ev: StudioContextualKeyboardEventLike | null | undefined,
  ctx?: StudioContextualTabContext,
  state?: StudioContextualTabRuntimeState
): StudioContextualTabAction | null {
  const shortcut = formatKeyboardEventShortcut(ev);
  if (!shortcut) return null;
  return findContextualActionByShortcut(shortcut, ctx, state);
}

/**
 * Searches contextual tab actions by label, id, command id, shortcut, description,
 * or tab label (case-insensitive). When `ctx` is provided, restricts matches to
 * contextual tabs currently eligible for `ctx`.
 */
export function searchContextualTabActions(
  query: string,
  ctx?: StudioContextualTabContext
): StudioContextualTabAction[] {
  const q = String(query ?? '').trim().toLowerCase();
  const tabs = ctx ? getActiveContextualTabs(ctx) : STUDIO_CONTEXTUAL_TABS;
  const results: StudioContextualTabAction[] = [];

  for (const tab of tabs) {
    const tabMatch = q.length > 0 && tab.label.toLowerCase().includes(q);
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        if (
          !q ||
          tabMatch ||
          act.label.toLowerCase().includes(q) ||
          act.id.toLowerCase().includes(q) ||
          (act.uiActionId && act.uiActionId.toLowerCase().includes(q)) ||
          (act.shortcut && act.shortcut.toLowerCase().includes(q)) ||
          act.description.toLowerCase().includes(q)
        ) {
          results.push(act);
        }
      }
    }
  }
  return results;
}

export interface StudioContextualTabCommandAudit {
  totalTabs: number;
  totalActions: number;
  workingActions: number;
  gatedActions: number;
  deadCommandIds: string[];
  missingIconActionIds: string[];
  invalidViewActionIds: string[];
}

/**
 * Audits all contextual tab actions against registered runtime command IDs
 * (e.g. from `studio-runtime.ts`), optional icon keys (e.g. from
 * `studio-nextgen-icons.ts`), and optional view IDs (e.g. from `studio-views.ts`).
 */
export function auditContextualTabCommands(
  registeredCommands: ReadonlySet<string> | readonly string[],
  knownIconKeys?: ReadonlySet<string> | readonly string[],
  knownViewIds?: ReadonlySet<string> | readonly string[]
): StudioContextualTabCommandAudit {
  const cmdSet =
    registeredCommands instanceof Set ? registeredCommands : new Set(registeredCommands);
  const iconSet =
    knownIconKeys === undefined
      ? null
      : knownIconKeys instanceof Set
        ? knownIconKeys
        : new Set(knownIconKeys);
  const viewSet =
    knownViewIds === undefined
      ? null
      : knownViewIds instanceof Set
        ? knownViewIds
        : new Set(knownViewIds);

  let totalActions = 0;
  let workingActions = 0;
  let gatedActions = 0;
  const deadCommandIds: string[] = [];
  const missingIconActionIds: string[] = [];
  const invalidViewActionIds: string[] = [];

  for (const tab of STUDIO_CONTEXTUAL_TABS) {
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        totalActions++;
        if (act.status === 'WORKING') workingActions++;
        else gatedActions++;
        if (act.uiActionId && !cmdSet.has(act.uiActionId)) {
          deadCommandIds.push(`${act.id}:${act.uiActionId}`);
        }
        if (iconSet && (!act.iconKey || !iconSet.has(act.iconKey))) {
          missingIconActionIds.push(act.id);
        }
        if (viewSet && act.viewId && !viewSet.has(act.viewId)) {
          invalidViewActionIds.push(`${act.id}:${act.viewId}`);
        }
      }
    }
  }

  return {
    totalTabs: STUDIO_CONTEXTUAL_TABS.length,
    totalActions,
    workingActions,
    gatedActions,
    deadCommandIds,
    missingIconActionIds,
    invalidViewActionIds,
  };
}

export interface StudioContextualTabSummaryEntry {
  id: StudioContextualTabId;
  label: string;
  groupCount: number;
  actionCount: number;
  workingCount: number;
  gatedCount: number;
  toggleCount: number;
  shortcutCount: number;
}

export interface StudioContextualTabParitySummary {
  totalTabs: number;
  totalGroups: number;
  totalActions: number;
  workingActions: number;
  gatedActions: number;
  uniqueCommandCount: number;
  shortcutCount: number;
  tabs: StudioContextualTabSummaryEntry[];
}

/**
 * Produces a deterministic parity summary across all contextual ribbon tabs
 * (tab/group/action/working/gated/toggle/shortcut counts and unique commands).
 */
export function getContextualTabSummary(): StudioContextualTabParitySummary {
  let totalGroups = 0;
  let totalActions = 0;
  let workingActions = 0;
  let gatedActions = 0;
  let shortcutCount = 0;
  const uniqueCommands = new Set<string>();
  const tabs: StudioContextualTabSummaryEntry[] = [];

  for (const tab of STUDIO_CONTEXTUAL_TABS) {
    let tabActions = 0;
    let tabWorking = 0;
    let tabGated = 0;
    let tabToggles = 0;
    let tabShortcuts = 0;
    totalGroups += tab.groups.length;
    for (const grp of tab.groups) {
      for (const act of grp.actions) {
        tabActions++;
        totalActions++;
        if (act.status === 'WORKING') {
          tabWorking++;
          workingActions++;
        } else {
          tabGated++;
          gatedActions++;
        }
        if (isContextualActionToggle(act)) tabToggles++;
        if (act.shortcut) {
          tabShortcuts++;
          shortcutCount++;
        }
        if (act.uiActionId) uniqueCommands.add(act.uiActionId);
      }
    }
    tabs.push({
      id: tab.id,
      label: tab.label,
      groupCount: tab.groups.length,
      actionCount: tabActions,
      workingCount: tabWorking,
      gatedCount: tabGated,
      toggleCount: tabToggles,
      shortcutCount: tabShortcuts,
    });
  }

  return {
    totalTabs: STUDIO_CONTEXTUAL_TABS.length,
    totalGroups,
    totalActions,
    workingActions,
    gatedActions,
    uniqueCommandCount: uniqueCommands.size,
    shortcutCount,
    tabs,
  };
}

/**
 * Compares `STUDIO_CONTEXTUAL_TABS` against an injected
 * `docs/studio-0578-ida-ui-spec.json` payload (`ribbon.contextualTabs`).
 * Pure and browser-safe: no filesystem or network I/O.
 */
export function getContextualTabSpecDelta(
  spec?: StudioContextualTabSpecInput | null
): StudioContextualTabSpecDelta {
  const rawSpecTabs = spec?.ribbon?.contextualTabs;
  const specTabs = Array.isArray(rawSpecTabs) ? rawSpecTabs : [];
  const registryTabs = STUDIO_CONTEXTUAL_TABS.map((tab) => tab.id);

  const specSet = new Set<string>(specTabs);
  const registrySet = new Set<string>(registryTabs);

  const missing = specTabs.filter((id) => !registrySet.has(id));
  const extra = registryTabs.filter((id) => !specSet.has(id));
  const orderMatches =
    specTabs.length === registryTabs.length &&
    specTabs.every((id, index) => id === registryTabs[index]);

  return {
    specCount: specTabs.length,
    registryCount: registryTabs.length,
    missingCount: missing.length,
    extraCount: extra.length,
    missing,
    extra,
    orderMatches,
  };
}
