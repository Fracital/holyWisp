/* Roblox Studio Ribbon Component
 * Self-contained ribbon with Home, Model, Avatar, Test, View, Plugins, and Settings tabs.
 * Reuses authentic extracted Roblox Studio 0.578 icons from /studio-icons/
 * and theme variables from studio-ui-shell.css.
 */
import './studio-ribbon.css';
import iconMapRaw from '../../../../docs/studio-0578-icon-map.json';

export interface StudioRibbonApi {
  runCommand(id: string, args?: unknown): void;
  state: Record<string, unknown>;
}

export interface StudioRibbonHandle {
  destroy(): void;
  refresh(): void;
  getActiveTab(): string;
  setActiveTab(tab: string | number): void;
  isCollapsed(): boolean;
  setCollapsed(collapsed: boolean): void;
}

interface IconMapShape {
  classImages: {
    url: string;
    tileSize: number;
    indices: Record<string, number>;
  };
  fileMenu: Record<string, string>;
  qab: Record<string, { icon16?: string; icon32?: string }>;
  ribbon: Record<string, { icon16?: string; icon32?: string }>;
  sharedUI: Record<string, string>;
}

const ICON_MAP = iconMapRaw as IconMapShape;

type PlayState = 'stopped' | 'playing' | 'paused' | 'server' | 'client';

interface NormalizedState {
  selectionCount: number;
  playState: PlayState;
  cameraMode: string;
  projection: 'perspective' | 'orthographic';
  theme: 'light' | 'dark';
  activeTool: string;
  canUndo: boolean;
  canRedo: boolean;
  dirty: boolean;
  fileMenuOpen: boolean;
  snapToGrid: boolean;
  gridSize: number;
  ribbonNextGen: boolean;
  ribbonDensity: 'normal' | 'compact';
  ribbonLabels: 'visible' | 'hidden';
  ribbonCollapsed: boolean;
  activeScriptPath: string;
  contextualTab: string;
  selectedGui: boolean;
  docks: Record<string, boolean>;
  toggles: Record<string, boolean>;
  lighting: {
    mode: string;
    lighting: boolean;
    materials: boolean;
    terrain: boolean;
    shadowmap: boolean;
    fog: boolean;
    bloom: boolean;
    atmosphere: boolean;
    colorCorrection: boolean;
    depthOfField: boolean;
    sunRays: boolean;
  };
}

interface RibbonButtonDef {
  id: string;
  command: string;
  args?: unknown;
  label: string;
  tooltip: string;
  size: 'large' | 'small';
  iconKey?: string;
  iconPath16?: string;
  iconPath32?: string;
  classSprite?: string;
  requiresSelection?: boolean;
  simRole?: 'play' | 'start' | 'pause' | 'stop' | 'restart' | 'step';
  activeWhen?: (s: NormalizedState) => boolean;
}

interface RibbonGroupDef {
  id: string;
  label: string;
  buttons: RibbonButtonDef[];
}

export interface RibbonTabDef {
  id: string;
  label: string;
  groups: RibbonGroupDef[];
  contextual?: 'script' | 'ui';
  visibleWhen?: (s: NormalizedState) => boolean;
}

interface QabButtonDef {
  id: string;
  command: string;
  label: string;
  iconKey: string;
  disabledWhen?: (s: NormalizedState) => boolean;
  activeWhen?: (s: NormalizedState) => boolean;
}

export const QAB_BUTTONS: QabButtonDef[] = [
  {
    id: 'qab-new',
    command: 'FileNew',
    label: 'New (Ctrl+N)',
    iconKey: 'fileNewAction',
  },
  {
    id: 'qab-open',
    command: 'FileOpen',
    label: 'Open (Ctrl+O)',
    iconKey: 'fileOpenAction',
  },
  {
    id: 'qab-save',
    command: 'FileSave',
    label: 'Save (Ctrl+S)',
    iconKey: 'fileSaveAction',
  },
  {
    id: 'qab-undo',
    command: 'EditUndo',
    label: 'Undo (Ctrl+Z)',
    iconKey: 'undoAction',
    disabledWhen: (s) => !s.canUndo,
  },
  {
    id: 'qab-redo',
    command: 'EditRedo',
    label: 'Redo (Ctrl+Y)',
    iconKey: 'redoAction',
    disabledWhen: (s) => !s.canRedo,
  },
  {
    id: 'qab-play',
    command: 'TestPlay',
    label: 'Play / Resume (F5)',
    iconKey: 'simulationPlayAction',
    disabledWhen: (s) => s.playState !== 'stopped' && s.playState !== 'paused',
    activeWhen: (s) => s.playState === 'playing',
  },
  {
    id: 'qab-pause',
    command: 'TestPause',
    label: 'Pause Simulation',
    iconKey: 'simulationPauseActionV2',
    disabledWhen: (s) => s.playState === 'stopped',
    activeWhen: (s) => s.playState === 'paused',
  },
  {
    id: 'qab-stop',
    command: 'TestStop',
    label: 'Stop (Shift+F5)',
    iconKey: 'simulationStopAction',
    disabledWhen: (s) => s.playState === 'stopped',
  },
];

export const STUDIO_RIBBON_TABS: RibbonTabDef[] = [
  {
    id: 'home',
    label: 'Home',
    groups: [
      {
        id: 'home-clipboard',
        label: 'Clipboard',
        buttons: [
          {
            id: 'home-paste',
            command: 'EditPaste',
            label: 'Paste',
            tooltip: 'Paste (Ctrl+V)',
            size: 'large',
            iconKey: 'pasteAction',
          },
          {
            id: 'home-cut',
            command: 'EditCut',
            label: 'Cut',
            tooltip: 'Cut selection (Ctrl+X)',
            size: 'small',
            iconKey: 'cutAction',
            requiresSelection: true,
          },
          {
            id: 'home-copy',
            command: 'EditCopy',
            label: 'Copy',
            tooltip: 'Copy selection (Ctrl+C)',
            size: 'small',
            iconKey: 'copyAction',
            requiresSelection: true,
          },
          {
            id: 'home-duplicate',
            command: 'ObjectDuplicate',
            label: 'Duplicate',
            tooltip: 'Duplicate selection (Ctrl+D)',
            size: 'small',
            iconKey: 'duplicateSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'home-paste-into',
            command: 'EditPasteInto',
            label: 'Paste Into',
            tooltip: 'Paste into selected parent (Ctrl+Shift+V)',
            size: 'small',
            iconKey: 'pasteAction',
          },
          {
            id: 'home-paste-orig',
            command: 'pasteAtOriginalLocationAction',
            label: 'Paste Original',
            tooltip: 'Paste at original location (Ctrl+Alt+V)',
            size: 'small',
            iconKey: 'pasteAction',
          },
          {
            id: 'home-paste-into-orig',
            command: 'pasteIntoAtOriginalLocationAction',
            label: 'Paste Into Orig',
            tooltip: 'Paste into selection at original location (Ctrl+Shift+Alt+V)',
            size: 'small',
            iconKey: 'pasteAction',
            requiresSelection: true,
          },
          {
            id: 'home-delete',
            command: 'EditDelete',
            label: 'Delete',
            tooltip: 'Delete selection (Del)',
            size: 'small',
            iconPath16: '/studio-icons/file_close.png',
            requiresSelection: true,
          },
        ],
      },
      {
        id: 'home-transform',
        label: 'Transform',
        buttons: [
          {
            id: 'home-select',
            command: 'ToolSelect',
            label: 'Select',
            tooltip: 'Select tool (Ctrl+1)',
            size: 'large',
            iconKey: 'advArrowToolAction',
            activeWhen: (s) => s.activeTool === 'select',
          },
          {
            id: 'home-move',
            command: 'ToolMove',
            label: 'Move',
            tooltip: 'Move tool (Ctrl+2)',
            size: 'large',
            iconKey: 'advTranslateAction',
            activeWhen: (s) => s.activeTool === 'move',
          },
          {
            id: 'home-scale',
            command: 'ToolScale',
            label: 'Scale',
            tooltip: 'Scale tool (Ctrl+3)',
            size: 'large',
            iconKey: 'resizeAction',
            activeWhen: (s) => s.activeTool === 'scale',
          },
          {
            id: 'home-rotate',
            command: 'ToolRotate',
            label: 'Rotate',
            tooltip: 'Rotate tool (Ctrl+4)',
            size: 'large',
            iconKey: 'advRotateAction',
            activeWhen: (s) => s.activeTool === 'rotate',
          },
          {
            id: 'home-pivot',
            command: 'ToolEditPivot',
            label: 'Pivot',
            tooltip: 'Edit pivot / Transform tool (Ctrl+5)',
            size: 'small',
            iconKey: 'editPivotAction',
            activeWhen: (s) => s.activeTool === 'pivot',
          },
          {
            id: 'home-anchor',
            command: 'ObjectToggleAnchor',
            label: 'Anchor',
            tooltip: 'Toggle Anchored property (Alt+A)',
            size: 'small',
            iconKey: 'anchorAction',
            requiresSelection: true,
            activeWhen: (s) => Boolean(s.toggles.anchored),
          },
          {
            id: 'home-unanchor',
            command: 'ObjectUnanchor',
            label: 'Unanchor',
            tooltip: 'Unanchor selected parts',
            size: 'small',
            iconKey: 'anchorAction',
            requiresSelection: true,
          },
          {
            id: 'home-lock',
            command: 'ObjectLock',
            label: 'Lock',
            tooltip: 'Lock selected parts (Alt+L)',
            size: 'small',
            iconKey: 'lockAction',
            requiresSelection: true,
          },
          {
            id: 'home-collisions',
            command: 'ToggleCollisions',
            label: 'Collisions',
            tooltip: 'Toggle part collision checking while dragging',
            size: 'small',
            iconKey: 'createNoCollisionConstraintAction',
            activeWhen: (s) => Boolean(s.toggles.collisionCheck),
          },
          {
            id: 'home-join-surfaces',
            command: 'ToggleJoinSurfaces',
            label: 'Join Surfaces',
            tooltip: 'Toggle automatic surface joining when placing parts',
            size: 'small',
            iconKey: 'createWeldConstraintAction',
            activeWhen: (s) => Boolean(s.toggles.joinSurfaces),
          },
          {
            id: 'home-local-space',
            command: 'ToggleLocalSpace',
            label: 'Local Space',
            tooltip: 'Toggle Local vs World transform axes (Ctrl+L)',
            size: 'small',
            iconKey: 'Transform',
            activeWhen: (s) => Boolean(s.toggles.localSpace),
          },
        ],
      },
      {
        id: 'home-position',
        label: 'Position',
        buttons: [
          {
            id: 'home-snap-grid',
            command: 'EditSnapToGrid',
            label: 'Snap to Grid',
            tooltip: 'Toggle Move grid snapping (Alt+G)',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.snapToGrid,
          },
          {
            id: 'home-snap-rotate',
            command: 'toggleRotateGridAction',
            label: 'Rotate Snap',
            tooltip: 'Toggle Rotate angle snapping',
            size: 'small',
            iconKey: 'advRotateAction',
            activeWhen: (s) => Boolean(s.toggles.snapRotate),
          },
          {
            id: 'home-align',
            command: 'ToolAlign',
            label: 'Align',
            tooltip: 'Align selected objects',
            size: 'small',
            iconKey: 'alignToolAction',
            requiresSelection: true,
          },
          {
            id: 'home-distribute',
            command: 'ToolDistribute',
            label: 'Distribute',
            tooltip: 'Distribute selected objects evenly',
            size: 'small',
            iconKey: 'createAlignPositionAction',
            requiresSelection: true,
          },
          {
            id: 'home-orientation',
            command: 'TransformOrientation',
            label: 'Orientation',
            tooltip: 'Edit selection orientation',
            size: 'small',
            iconKey: 'createAlignOrientationAction',
            requiresSelection: true,
          },
          {
            id: 'home-pos-position',
            command: 'TransformPosition',
            label: 'Position',
            tooltip: 'Edit selection position',
            size: 'small',
            iconKey: 'advTranslateAction',
            requiresSelection: true,
          },
          {
            id: 'home-size',
            command: 'TransformSize',
            label: 'Size',
            tooltip: 'Edit selection size',
            size: 'small',
            iconKey: 'resizeAction',
            requiresSelection: true,
          },
          {
            id: 'home-pos-pivot',
            command: 'TransformPivot',
            label: 'Pivot',
            tooltip: 'Reset selection pivot',
            size: 'small',
            iconKey: 'clearPivotAction',
            requiresSelection: true,
          },
          {
            id: 'home-pos-rotate',
            command: 'TransformRotate90',
            label: 'Rotate',
            tooltip: 'Rotate selection 90 degrees (Ctrl+R)',
            size: 'small',
            iconKey: 'advRotateAction',
            requiresSelection: true,
          },
        ],
      },
      {
        id: 'home-model',
        label: 'Model',
        buttons: [
          {
            id: 'home-insert',
            command: 'InsertObject',
            args: { className: 'Part' },
            label: 'Part',
            tooltip: 'Insert Part into Workspace',
            size: 'large',
            iconKey: 'placePartAction',
          },
          {
            id: 'home-terrain',
            command: 'ViewAdvancedTerrain',
            args: 'terrain',
            label: 'Terrain',
            tooltip: 'Open Terrain Editor',
            size: 'large',
            iconKey: 'toggleTerrainToolsDockAction',
            activeWhen: (s) => s.lighting.terrain,
          },
          {
            id: 'home-import-3d',
            command: 'meshImporterAction',
            label: 'Import 3D',
            tooltip: 'Import 3D mesh or model',
            size: 'large',
            iconKey: 'meshImporterAction',
          },
          {
            id: 'home-group',
            command: 'ObjectGroup',
            label: 'Group',
            tooltip: 'Group selection as Model (Ctrl+G)',
            size: 'small',
            iconKey: 'groupSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'home-ungroup',
            command: 'ObjectUngroup',
            label: 'Ungroup',
            tooltip: 'Ungroup selected Model (Ctrl+U)',
            size: 'small',
            iconKey: 'ungroupSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'home-model-from-sel',
            command: 'ObjectModelFromSelection',
            label: 'Model From Selection',
            tooltip: 'Create Model from selection',
            size: 'small',
            classSprite: 'Model',
            requiresSelection: true,
          },
          {
            id: 'home-materials',
            command: 'MaterialManagerOpen',
            label: 'Materials',
            tooltip: 'Open Material Manager',
            size: 'small',
            iconKey: 'materialManagerAction',
          },
          {
            id: 'home-color',
            command: 'ObjectColorPicker',
            label: 'Color',
            tooltip: 'Set part color',
            size: 'small',
            iconKey: 'actionColorSelector',
            requiresSelection: true,
          },
          {
            id: 'home-make-material',
            command: 'MaterialGeneratorOpen',
            label: 'Make',
            tooltip: 'Open Material Generator',
            size: 'small',
            iconKey: 'materialGeneratorAction',
            iconPath16: '/studio-icons/ribbon_material_16.png',
          },
          {
            id: 'home-reset-material',
            command: 'ObjectResetAppearance',
            label: 'Reset',
            tooltip: 'Reset material and color',
            size: 'small',
            iconKey: 'clearPivotAction',
            requiresSelection: true,
          },
          {
            id: 'home-apply-material',
            command: 'ObjectApplyMaterial',
            label: 'Apply',
            tooltip: 'Apply active material to selection',
            size: 'small',
            iconKey: 'materialManagerAction',
            requiresSelection: true,
          },
        ],
      },
      {
        id: 'home-animation',
        label: 'Animation',
        buttons: [
          {
            id: 'home-animate',
            command: 'AnimationEditorOpen',
            label: 'Animate',
            tooltip: 'Open Animation Editor',
            size: 'large',
            iconKey: 'animationEditorAction',
          },
          {
            id: 'home-rig',
            command: 'RigBuilderOpen',
            label: 'Rig',
            tooltip: 'Open Rig Builder',
            size: 'large',
            iconKey: 'rigBuilderAction',
          },
          {
            id: 'home-bake',
            command: 'AnimationBake',
            label: 'Bake',
            tooltip: 'Bake animation keyframes',
            size: 'small',
            classSprite: 'Keyframe',
          },
          {
            id: 'home-import-anim',
            command: 'AnimationImport',
            label: 'Import',
            tooltip: 'Import animation asset',
            size: 'small',
            iconKey: 'meshImporterAction',
          },
          {
            id: 'home-export-anim',
            command: 'AnimationExport',
            label: 'Export',
            tooltip: 'Export animation asset',
            size: 'small',
            iconPath16: '/studio-icons/file_publish.png',
          },
        ],
      },
      {
        id: 'home-plugins',
        label: 'Plugins',
        buttons: [
          {
            id: 'home-plugin-mgr',
            command: 'PluginsManage',
            label: 'Plugin Manager',
            tooltip: 'Open Plugin Manager',
            size: 'large',
            iconKey: 'managePluginsAction',
          },
          {
            id: 'home-command-bar',
            command: 'ViewCommandBar',
            label: 'Command Bar',
            tooltip: 'Toggle Command Bar',
            size: 'large',
            iconKey: 'viewCommandBarAction',
            activeWhen: (s) => Boolean(s.docks.commandBar),
          },
        ],
      },
      {
        id: 'home-view',
        label: 'View',
        buttons: [
          {
            id: 'home-toolbox',
            command: 'ViewToolbox',
            label: 'Toolbox',
            tooltip: 'Toggle Toolbox',
            size: 'large',
            iconKey: 'luaToolboxAction',
            activeWhen: (s) => Boolean(s.docks.toolbox),
          },
          {
            id: 'home-explorer',
            command: 'ViewExplorer',
            label: 'Explorer',
            tooltip: 'Toggle Explorer panel',
            size: 'small',
            iconKey: 'toggleObjectExplorerDockAction',
            activeWhen: (s) => Boolean(s.docks.explorer),
          },
          {
            id: 'home-properties',
            command: 'ViewProperties',
            label: 'Properties',
            tooltip: 'Toggle Properties panel',
            size: 'small',
            iconKey: 'togglePropertiesDockAction',
            activeWhen: (s) => Boolean(s.docks.properties),
          },
          {
            id: 'home-output',
            command: 'ViewOutput',
            label: 'Output',
            tooltip: 'Toggle Output panel',
            size: 'small',
            iconKey: 'toggleOutputWindowDockAction',
            activeWhen: (s) => Boolean(s.docks.output),
          },
          {
            id: 'home-script-editor',
            command: 'ViewScriptEditor',
            label: 'Script Editor',
            tooltip: 'Toggle Script Editor',
            size: 'small',
            iconKey: 'ScriptLargeAction',
            activeWhen: (s) => Boolean(s.docks.scriptEditor),
          },
          {
            id: 'home-asset-editor',
            command: 'ViewAssetManager',
            label: 'Asset Editor',
            tooltip: 'Toggle Asset Manager',
            size: 'small',
            iconKey: 'toggleAssetManagerDockAction',
            activeWhen: (s) => Boolean(s.docks.assetEditor),
          },
          {
            id: 'home-game-settings',
            command: 'GameSettingsOpen',
            label: 'Game Settings',
            tooltip: 'Open Game Settings',
            size: 'small',
            iconKey: 'luaGameSettingsAction',
          },
        ],
      },
      {
        id: 'home-help',
        label: 'Help',
        buttons: [
          {
            id: 'home-docs',
            command: 'HelpDocumentation',
            label: 'Documentation',
            tooltip: 'Open Creator Documentation',
            size: 'small',
            iconPath16: '/studio-icons/file_help.png',
          },
          {
            id: 'home-tutorials',
            command: 'HelpTutorials',
            label: 'Tutorials',
            tooltip: 'Open Studio Tutorials',
            size: 'small',
            iconKey: 'objectBrowserAction',
          },
          {
            id: 'home-report',
            command: 'HelpReportBug',
            label: 'Report',
            tooltip: 'Report an issue',
            size: 'small',
            iconKey: 'toggleStudioInternalDebuggerDockAction',
          },
          {
            id: 'home-about',
            command: 'HelpAbout',
            label: 'About',
            tooltip: 'About Roblox Studio',
            size: 'small',
            iconPath16: '/studio-icons/file_about.png',
          },
        ],
      },
    ],
  },
  {
    id: 'model',
    label: 'Model',
    groups: [
      {
        id: 'model-edit',
        label: 'Edit',
        buttons: [
          {
            id: 'model-edit-btn',
            command: 'ObjectEdit',
            label: 'Edit',
            tooltip: 'Edit selected object',
            size: 'large',
            iconKey: 'Transform',
            requiresSelection: true,
          },
          {
            id: 'model-rename',
            command: 'ObjectRename',
            label: 'Rename',
            tooltip: 'Rename selected object (F2)',
            size: 'small',
            iconKey: 'createTextBoxAction',
            requiresSelection: true,
          },
          {
            id: 'model-delete',
            command: 'EditDelete',
            label: 'Delete',
            tooltip: 'Delete selection (Del)',
            size: 'small',
            iconPath16: '/studio-icons/file_close.png',
            requiresSelection: true,
          },
          {
            id: 'model-duplicate',
            command: 'ObjectDuplicate',
            label: 'Duplicate',
            tooltip: 'Duplicate selection (Ctrl+D)',
            size: 'small',
            iconKey: 'duplicateSelectionAction',
            requiresSelection: true,
          },
        ],
      },
      {
        id: 'model-selection',
        label: 'Selection',
        buttons: [
          {
            id: 'model-select-all',
            command: 'EditSelectAll',
            label: 'Select All',
            tooltip: 'Select all objects (Ctrl+A)',
            size: 'small',
            iconKey: 'selectAllAction',
          },
          {
            id: 'model-deselect',
            command: 'EditDeselect',
            label: 'Deselect',
            tooltip: 'Clear current selection (Ctrl+Shift+A)',
            size: 'small',
            iconKey: 'selectChildrenAction',
            requiresSelection: true,
          },
          {
            id: 'model-invert-sel',
            command: 'EditInvertSelection',
            label: 'Invert Selection',
            tooltip: 'Invert current selection',
            size: 'small',
            iconKey: 'actionSelectMenu',
          },
          {
            id: 'model-select-children',
            command: 'selectChildrenAction',
            label: 'Select Children',
            tooltip: 'Select children of selected instances',
            size: 'small',
            iconKey: 'selectChildrenAction',
            requiresSelection: true,
          },
        ],
      },
      {
        id: 'model-grouping',
        label: 'Group',
        buttons: [
          {
            id: 'model-group',
            command: 'ObjectGroup',
            label: 'Group',
            tooltip: 'Group selection as Model (Ctrl+G)',
            size: 'large',
            iconKey: 'groupSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-group-folder',
            command: 'groupSelectionFolderAction',
            label: 'Group Folder',
            tooltip: 'Group selection as Folder (Alt+Ctrl+G)',
            size: 'small',
            iconKey: 'groupSelectionFolderAction',
            requiresSelection: true,
          },
          {
            id: 'model-ungroup',
            command: 'ObjectUngroup',
            label: 'Ungroup',
            tooltip: 'Ungroup selected Model (Ctrl+U)',
            size: 'large',
            iconKey: 'ungroupSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-from-sel',
            command: 'ObjectModelFromSelection',
            label: 'Model From Selection',
            tooltip: 'Create Model from selection',
            size: 'large',
            classSprite: 'Model',
            requiresSelection: true,
          },
        ],
      },
      {
        id: 'model-transform',
        label: 'Transform',
        buttons: [
          {
            id: 'model-pivot',
            command: 'ToolEditPivot',
            label: 'Pivot',
            tooltip: 'Edit pivot / Transform tool (Ctrl+5)',
            size: 'large',
            iconKey: 'editPivotAction',
            activeWhen: (s) => s.activeTool === 'pivot',
          },
          {
            id: 'model-reset-pivot',
            command: 'resetPivotAction',
            label: 'Reset Pivot',
            tooltip: 'Reset selected part pivot to bounding-box center',
            size: 'small',
            iconKey: 'clearPivotAction',
            requiresSelection: true,
          },
          {
            id: 'model-snap-pivot',
            command: 'snapPivotToGeometryAction',
            label: 'Snap Pivot',
            tooltip: 'Toggle snapping pivot edits to part geometry',
            size: 'small',
            iconKey: 'editPivotAction',
          },
          {
            id: 'model-scale',
            command: 'ToolScale',
            label: 'Scale',
            tooltip: 'Scale tool (Ctrl+3)',
            size: 'large',
            iconKey: 'resizeAction',
            activeWhen: (s) => s.activeTool === 'scale',
          },
          {
            id: 'model-snap',
            command: 'EditSnapToGrid',
            label: 'Snap',
            tooltip: 'Toggle Snap to Grid (Alt+G)',
            size: 'large',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.snapToGrid,
          },
          {
            id: 'model-snap-rotate',
            command: 'toggleRotateGridAction',
            label: 'Rotate Snap',
            tooltip: 'Toggle Rotate angle snapping',
            size: 'small',
            iconKey: 'advRotateAction',
            activeWhen: (s) => Boolean(s.toggles.snapRotate),
          },
          {
            id: 'model-collisions',
            command: 'ToggleCollisions',
            label: 'Collisions',
            tooltip: 'Toggle part collision checking while dragging',
            size: 'small',
            iconKey: 'createNoCollisionConstraintAction',
            activeWhen: (s) => Boolean(s.toggles.collisionCheck),
          },
          {
            id: 'model-join-surfaces',
            command: 'ToggleJoinSurfaces',
            label: 'Join Surfaces',
            tooltip: 'Toggle automatic surface joining when placing parts',
            size: 'small',
            iconKey: 'createWeldConstraintAction',
            activeWhen: (s) => Boolean(s.toggles.joinSurfaces),
          },
          {
            id: 'model-local-space',
            command: 'ToggleLocalSpace',
            label: 'Local Space',
            tooltip: 'Toggle Local vs World transform axes (Ctrl+L)',
            size: 'small',
            iconKey: 'Transform',
            activeWhen: (s) => Boolean(s.toggles.localSpace),
          },
        ],
      },
      {
        id: 'model-appearance',
        label: 'Appearance',
        buttons: [
          {
            id: 'model-material',
            command: 'MaterialManagerOpen',
            label: 'Material',
            tooltip: 'Open Material Manager',
            size: 'large',
            iconKey: 'materialManagerAction',
          },
          {
            id: 'model-color',
            command: 'ObjectColorPicker',
            label: 'Color',
            tooltip: 'Set part color',
            size: 'large',
            iconKey: 'actionColorSelector',
            requiresSelection: true,
          },
          {
            id: 'model-transparency',
            command: 'ObjectTransparency',
            label: 'Transparency',
            tooltip: 'Adjust selection transparency',
            size: 'small',
            iconKey: 'toggleGridMaterialAction',
            requiresSelection: true,
          },
          {
            id: 'model-reflection',
            command: 'ObjectReflectance',
            label: 'Reflection',
            tooltip: 'Adjust selection reflectance',
            size: 'small',
            iconKey: 'Sparkles',
            requiresSelection: true,
          },
          {
            id: 'model-insert-part',
            command: 'InsertObject',
            args: { className: 'Part' },
            label: 'Insert Part',
            tooltip: 'Insert a new Part',
            size: 'small',
            iconKey: 'PartLargeAction',
          },
          {
            id: 'model-insert-object',
            command: 'InsertObject',
            label: 'Insert Object',
            tooltip: 'Open Insert Object picker (Ctrl+I)',
            size: 'small',
            iconKey: 'toggleBasicObjectsDockAction',
          },
        ],
      },
      {
        id: 'model-physics',
        label: 'Constraints',
        buttons: [
          {
            id: 'model-anchors',
            command: 'ObjectToggleAnchor',
            label: 'Anchors',
            tooltip: 'Toggle Anchored property (Alt+A)',
            size: 'large',
            iconKey: 'anchorAction',
            requiresSelection: true,
            activeWhen: (s) => Boolean(s.toggles.anchored),
          },
          {
            id: 'model-lock',
            command: 'ObjectLock',
            label: 'Lock',
            tooltip: 'Lock selected parts (Alt+L)',
            size: 'small',
            iconKey: 'lockAction',
            requiresSelection: true,
          },
          {
            id: 'model-unlock',
            command: 'ObjectUnlock',
            label: 'Unlock',
            tooltip: 'Unlock selected or all parts',
            size: 'small',
            iconKey: 'unlockAllAction',
          },
          {
            id: 'model-joints',
            command: 'ObjectCreateJoint',
            label: 'Joints',
            tooltip: 'Create Weld or Constraint joint',
            size: 'large',
            iconKey: 'createWeldConstraintAction',
            requiresSelection: true,
          },
          {
            id: 'model-union',
            command: 'SolidModelUnion',
            label: 'Union',
            tooltip: 'Union selected parts (Ctrl+Shift+G)',
            size: 'small',
            iconKey: 'unionSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-intersect',
            command: 'ModelIntersect',
            label: 'Intersect',
            tooltip: 'Intersect selected parts',
            size: 'small',
            iconKey: 'intersectSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-negate',
            command: 'SolidModelNegate',
            label: 'Negate',
            tooltip: 'Negate selected parts (Ctrl+Shift+N)',
            size: 'small',
            iconKey: 'negateSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-separate',
            command: 'SolidModelSeparate',
            label: 'Separate',
            tooltip: 'Separate union operation (Ctrl+Shift+U)',
            size: 'small',
            iconKey: 'separateSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-collision-groups',
            command: 'collisionGroupsEditorAction',
            label: 'Collision Groups',
            tooltip: 'Open Collision Groups Editor',
            size: 'small',
            iconKey: 'collisionGroupsEditorAction',
          },
          {
            id: 'model-show-welds',
            command: 'showWeldsAction',
            label: 'Show Welds',
            tooltip: 'Toggle Weld constraint visualization',
            size: 'small',
            iconKey: 'showWeldsAction',
            activeWhen: (s) => Boolean(s.toggles.showWelds),
          },
          {
            id: 'model-constraint-details',
            command: 'showConstraintDetailsAction',
            label: 'Constraint Details',
            tooltip: 'Toggle Constraint details visualization',
            size: 'small',
            iconKey: 'showConstraintDetailsAction',
            activeWhen: (s) => Boolean(s.toggles.showConstraintDetails),
          },
        ],
      },
      {
        id: 'model-gameplay',
        label: 'Gameplay',
        buttons: [
          {
            id: 'model-click-detector',
            command: 'InsertObject',
            args: { className: 'ClickDetector' },
            label: 'ClickDetector',
            tooltip: 'Insert ClickDetector into selected part',
            size: 'small',
            classSprite: 'ClickDetector',
          },
          {
            id: 'model-proximity-prompt',
            command: 'InsertObject',
            args: { className: 'ProximityPrompt' },
            label: 'ProximityPrompt',
            tooltip: 'Insert ProximityPrompt interaction',
            size: 'small',
            classSprite: 'ProximityPrompt',
          },
          {
            id: 'model-tool',
            command: 'InsertObject',
            args: { className: 'Tool' },
            label: 'Tool',
            tooltip: 'Insert equippable Tool',
            size: 'small',
            classSprite: 'Tool',
          },
          {
            id: 'model-remote-event',
            command: 'InsertObject',
            args: { className: 'RemoteEvent' },
            label: 'RemoteEvent',
            tooltip: 'Insert RemoteEvent for client-server messaging',
            size: 'small',
            classSprite: 'RemoteEvent',
          },
          {
            id: 'model-remote-fn',
            command: 'InsertObject',
            args: { className: 'RemoteFunction' },
            label: 'RemoteFunction',
            tooltip: 'Insert RemoteFunction for client-server RPC',
            size: 'small',
            classSprite: 'RemoteFunction',
          },
          {
            id: 'model-attachment',
            command: 'InsertObject',
            args: { className: 'Attachment' },
            label: 'Attachment',
            tooltip: 'Insert Attachment point on selected part',
            size: 'small',
            classSprite: 'Attachment',
          },
        ],
      },
      {
        id: 'model-effects',
        label: 'Effects',
        buttons: [
          {
            id: 'model-point-light',
            command: 'InsertObject',
            args: { className: 'PointLight' },
            label: 'PointLight',
            tooltip: 'Insert PointLight',
            size: 'small',
            classSprite: 'PointLight',
          },
          {
            id: 'model-spot-light',
            command: 'InsertObject',
            args: { className: 'SpotLight' },
            label: 'SpotLight',
            tooltip: 'Insert SpotLight',
            size: 'small',
            classSprite: 'SpotLight',
          },
          {
            id: 'model-surface-light',
            command: 'InsertObject',
            args: { className: 'SurfaceLight' },
            label: 'SurfaceLight',
            tooltip: 'Insert SurfaceLight',
            size: 'small',
            classSprite: 'SurfaceLight',
          },
          {
            id: 'model-particle-emitter',
            command: 'InsertObject',
            args: { className: 'ParticleEmitter' },
            label: 'Particles',
            tooltip: 'Insert ParticleEmitter',
            size: 'small',
            classSprite: 'ParticleEmitter',
          },
          {
            id: 'model-sound',
            command: 'InsertObject',
            args: { className: 'Sound' },
            label: 'Sound',
            tooltip: 'Insert Sound object',
            size: 'small',
            classSprite: 'Sound',
          },
          {
            id: 'model-highlight',
            command: 'InsertObject',
            args: { className: 'Highlight' },
            label: 'Highlight',
            tooltip: 'Insert Highlight outline effect',
            size: 'small',
            classSprite: 'Highlight',
          },
        ],
      },
      {
        id: 'model-constraint-inserts',
        label: 'Create Constraint',
        buttons: [
          {
            id: 'model-weld-constraint',
            command: 'InsertObject',
            args: { className: 'WeldConstraint' },
            label: 'WeldConstraint',
            tooltip: 'Insert WeldConstraint between parts',
            size: 'small',
            classSprite: 'WeldConstraint',
          },
          {
            id: 'model-hinge-constraint',
            command: 'InsertObject',
            args: { className: 'HingeConstraint' },
            label: 'Hinge',
            tooltip: 'Insert HingeConstraint',
            size: 'small',
            classSprite: 'HingeConstraint',
          },
          {
            id: 'model-spring-constraint',
            command: 'InsertObject',
            args: { className: 'SpringConstraint' },
            label: 'Spring',
            tooltip: 'Insert SpringConstraint',
            size: 'small',
            classSprite: 'SpringConstraint',
          },
          {
            id: 'model-rope-constraint',
            command: 'InsertObject',
            args: { className: 'RopeConstraint' },
            label: 'Rope',
            tooltip: 'Insert RopeConstraint',
            size: 'small',
            classSprite: 'RopeConstraint',
          },
          {
            id: 'model-align-position',
            command: 'InsertObject',
            args: { className: 'AlignPosition' },
            label: 'AlignPosition',
            tooltip: 'Insert AlignPosition constraint',
            size: 'small',
            classSprite: 'AlignPosition',
          },
          {
            id: 'model-align-orientation',
            command: 'InsertObject',
            args: { className: 'AlignOrientation' },
            label: 'AlignOrientation',
            tooltip: 'Insert AlignOrientation constraint',
            size: 'small',
            classSprite: 'AlignOrientation',
          },
        ],
      },
    ],
  },
  {
    id: 'avatar',
    label: 'Avatar',
    groups: [
      {
        id: 'avatar-tools',
        label: 'Tools',
        buttons: [
          {
            id: 'avatar-select',
            command: 'ToolSelect',
            label: 'Select',
            tooltip: 'Select tool (Ctrl+1)',
            size: 'large',
            iconKey: 'advArrowToolAction',
            activeWhen: (s) => s.activeTool === 'select',
          },
          {
            id: 'avatar-move',
            command: 'ToolMove',
            label: 'Move',
            tooltip: 'Move tool (Ctrl+2)',
            size: 'large',
            iconKey: 'advTranslateAction',
            activeWhen: (s) => s.activeTool === 'move',
          },
          {
            id: 'avatar-scale',
            command: 'ToolScale',
            label: 'Scale',
            tooltip: 'Scale tool (Ctrl+3)',
            size: 'large',
            iconKey: 'resizeAction',
            activeWhen: (s) => s.activeTool === 'scale',
          },
          {
            id: 'avatar-rotate',
            command: 'ToolRotate',
            label: 'Rotate',
            tooltip: 'Rotate tool (Ctrl+4)',
            size: 'large',
            iconKey: 'advRotateAction',
            activeWhen: (s) => s.activeTool === 'rotate',
          },
          {
            id: 'avatar-snap',
            command: 'EditSnapToGrid',
            label: 'Snap',
            tooltip: 'Toggle Snap to Grid (Alt+G)',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.snapToGrid,
          },
          {
            id: 'avatar-snap-rotate',
            command: 'toggleRotateGridAction',
            label: 'Rotate Snap',
            tooltip: 'Toggle Rotate angle snapping',
            size: 'small',
            iconKey: 'advRotateAction',
            activeWhen: (s) => Boolean(s.toggles.snapRotate),
          },
          {
            id: 'avatar-collisions',
            command: 'ToggleCollisions',
            label: 'Collisions',
            tooltip: 'Toggle part collision checking',
            size: 'small',
            iconKey: 'createNoCollisionConstraintAction',
            activeWhen: (s) => Boolean(s.toggles.collisionCheck),
          },
          {
            id: 'avatar-join-surfaces',
            command: 'ToggleJoinSurfaces',
            label: 'Join Surfaces',
            tooltip: 'Toggle automatic surface joining',
            size: 'small',
            iconKey: 'createWeldConstraintAction',
            activeWhen: (s) => Boolean(s.toggles.joinSurfaces),
          },
        ],
      },
      {
        id: 'avatar-file',
        label: 'File',
        buttons: [
          {
            id: 'avatar-import-3d',
            command: 'meshImporterAction',
            label: 'Import 3D',
            tooltip: 'Import 3D character, mesh, or avatar asset',
            size: 'large',
            iconKey: 'meshImporterAction',
          },
        ],
      },
      {
        id: 'avatar-accessory',
        label: 'Accessory',
        buttons: [
          {
            id: 'avatar-accessory-fit',
            command: 'InsertObject',
            args: { className: 'Accessory' },
            label: 'Accessory Fitting',
            tooltip: 'Insert and fit an Accessory on a rig',
            size: 'large',
            iconKey: 'createAccessoryAction',
          },
          {
            id: 'avatar-layered-clothing',
            command: 'InsertObject',
            args: { className: 'WrapLayer' },
            label: 'Layered Clothing',
            tooltip: 'Insert WrapLayer for layered clothing',
            size: 'large',
            iconKey: 'layeredClothingEditorAction',
          },
          {
            id: 'avatar-wrap-target',
            command: 'InsertObject',
            args: { className: 'WrapTarget' },
            label: 'WrapTarget',
            tooltip: 'Insert WrapTarget cage mesh for avatar body',
            size: 'small',
            classSprite: 'WrapTarget',
          },
        ],
      },
      {
        id: 'avatar-rig',
        label: 'Rig',
        buttons: [
          {
            id: 'avatar-rig-builder',
            command: 'RigBuilderOpen',
            label: 'Rig Builder',
            tooltip: 'Open Rig Builder to insert R15/R6 character rigs',
            size: 'large',
            iconKey: 'rigBuilderAction',
          },
          {
            id: 'avatar-humanoid',
            command: 'InsertObject',
            args: { className: 'Humanoid' },
            label: 'Humanoid',
            tooltip: 'Insert Humanoid into selected model',
            size: 'small',
            classSprite: 'Humanoid',
          },
          {
            id: 'avatar-motor6d',
            command: 'InsertObject',
            args: { className: 'Motor6D' },
            label: 'Motor6D',
            tooltip: 'Insert Motor6D rig joint',
            size: 'small',
            classSprite: 'Motor6D',
          },
        ],
      },
      {
        id: 'avatar-animation',
        label: 'Animation',
        buttons: [
          {
            id: 'avatar-anim-editor',
            command: 'AnimationEditorOpen',
            label: 'Animation Editor',
            tooltip: 'Open Animation Clip Editor',
            size: 'large',
            iconKey: 'animationEditorAction',
          },
          {
            id: 'avatar-anim-bake',
            command: 'AnimationBake',
            label: 'Bake',
            tooltip: 'Bake animation keyframes',
            size: 'small',
            classSprite: 'Keyframe',
          },
          {
            id: 'avatar-anim-import',
            command: 'AnimationImport',
            label: 'Import',
            tooltip: 'Import animation asset',
            size: 'small',
            iconKey: 'meshImporterAction',
          },
          {
            id: 'avatar-anim-export',
            command: 'AnimationExport',
            label: 'Export',
            tooltip: 'Export animation asset',
            size: 'small',
            iconPath16: '/studio-icons/file_publish.png',
          },
        ],
      },
      {
        id: 'avatar-unification',
        label: 'Avatar Settings',
        buttons: [
          {
            id: 'avatar-settings',
            command: 'avatarSettingsAction',
            label: 'Avatar Setup',
            tooltip: 'Open Avatar Settings and R15/R6 configuration',
            size: 'large',
            iconKey: 'r15migratorAction',
          },
          {
            id: 'avatar-classic',
            command: 'SettingsOpenAvatar',
            label: 'Classic R6/R15',
            tooltip: 'Configure classic avatar scaling and animation',
            size: 'large',
            iconKey: 'robloxClassicAction',
          },
          {
            id: 'avatar-adaptive-anim',
            command: 'adaptiveAnimationSupportAction',
            label: 'Adaptive Anim',
            tooltip: 'Toggle Adaptive Animation retargeting support',
            size: 'small',
            iconKey: 'animationEditorAction',
          },
        ],
      },
    ],
  },
  {
    id: 'test',
    label: 'Test',
    groups: [
      {
        id: 'test-simulation',
        label: 'Simulation',
        buttons: [
          {
            id: 'test-play',
            command: 'TestPlay',
            label: 'Play',
            tooltip: 'Play or resume solo (F5)',
            size: 'large',
            iconKey: 'simulationPlayAction',
            simRole: 'play',
            activeWhen: (s) => s.playState === 'playing',
          },
          {
            id: 'test-play-here',
            command: 'simulationPlayFromCameraAction',
            label: 'Play Here',
            tooltip: 'Play solo spawning character at current camera position',
            size: 'large',
            iconKey: 'simulationPlayFromCameraAction',
            simRole: 'start',
          },
          {
            id: 'test-pause',
            command: 'TestPause',
            label: 'Pause',
            tooltip: 'Pause simulation',
            size: 'large',
            iconKey: 'simulationPauseActionV2',
            simRole: 'pause',
            activeWhen: (s) => s.playState === 'paused',
          },
          {
            id: 'test-stop',
            command: 'TestStop',
            label: 'Stop',
            tooltip: 'Stop simulation (Shift+F5)',
            size: 'large',
            iconKey: 'simulationResetAction',
            simRole: 'stop',
          },
          {
            id: 'test-restart',
            command: 'TestRestart',
            label: 'Restart',
            tooltip: 'Restart simulation session',
            size: 'large',
            iconKey: 'simulationResumeActionV2',
            simRole: 'restart',
          },
          {
            id: 'test-step-forward',
            command: 'simulationStepForwardAction',
            label: 'Step',
            tooltip: 'Step simulation forward one frame while paused',
            size: 'small',
            iconKey: 'simulationResumeActionV2',
            simRole: 'step',
          },
        ],
      },
      {
        id: 'test-run',
        label: 'Run',
        buttons: [
          {
            id: 'test-run-server',
            command: 'TestRunServer',
            label: 'Run Server',
            tooltip: 'Run server simulation without player (F8)',
            size: 'large',
            iconKey: 'simulationRunAction',
            simRole: 'start',
            activeWhen: (s) => s.playState === 'server',
          },
          {
            id: 'test-run-client',
            command: 'TestRunClient',
            label: 'Run Client',
            tooltip: 'Run client simulation view',
            size: 'large',
            iconKey: 'simulationToggleAccuratePlaySoloAction',
            simRole: 'start',
            activeWhen: (s) => s.playState === 'client',
          },
        ],
      },
      {
        id: 'test-clients',
        label: 'Clients and Servers',
        buttons: [
          {
            id: 'test-server',
            command: 'TestStartServer',
            label: 'Test Server',
            tooltip: 'Start local test server',
            size: 'large',
            iconKey: 'startServerAndPlayersAction',
          },
          {
            id: 'test-multiplayer',
            command: 'TestMultiplayer',
            label: 'Multiplayer',
            tooltip: 'Launch local server and client instances',
            size: 'large',
            iconKey: 'startServerAndPlayersAction',
          },
          {
            id: 'test-team-test',
            command: 'TestTeamTest',
            label: 'Team Test',
            tooltip: 'Start Team Test session',
            size: 'large',
            iconKey: 'startTeamTestAction',
          },
          {
            id: 'test-clean',
            command: 'TestCleanup',
            label: 'Clean',
            tooltip: 'Clean up running test servers and clients',
            size: 'large',
            iconKey: 'cleanupServersAndPlayersAction',
          },
        ],
      },
      {
        id: 'test-emulation',
        label: 'Emulation',
        buttons: [
          {
            id: 'test-ui',
            command: 'TestUIEmulator',
            label: 'UI Test',
            tooltip: 'Toggle Device and UI Emulator',
            size: 'large',
            iconKey: 'deviceEmulatorToggleAction',
            activeWhen: (s) => Boolean(s.toggles.uiTest),
          },
          {
            id: 'test-player-emulator',
            command: 'playerEmulatorToggleAction',
            label: 'Player',
            tooltip: 'Toggle Player Emulator (Locale & PolicyService)',
            size: 'large',
            iconKey: 'rigBuilderAction',
            activeWhen: (s) => Boolean(s.toggles.playerEmulator),
          },
          {
            id: 'test-mute',
            command: 'TestToggleMute',
            label: 'Mute',
            tooltip: 'Mute simulation audio',
            size: 'large',
            iconKey: 'audioToggleAction',
            activeWhen: (s) => Boolean(s.toggles.muted),
          },
        ],
      },
      {
        id: 'test-diagnostics',
        label: 'Diagnostics',
        buttons: [
          {
            id: 'test-profile',
            command: 'TestMicroProfiler',
            label: 'Profile',
            tooltip: 'Toggle MicroProfiler',
            size: 'large',
            iconKey: 'toggleTaskSchedulerDockAction',
            activeWhen: (s) => Boolean(s.toggles.profiler),
          },
          {
            id: 'test-performance',
            command: 'TestPerformanceStats',
            label: 'Performance',
            tooltip: 'Toggle Script Performance and Diagnostics',
            size: 'large',
            iconKey: 'toggleDiagnosticsDockAction',
            activeWhen: (s) => Boolean(s.toggles.performance),
          },
          {
            id: 'test-statistics',
            command: 'TestStatistics',
            label: 'Statistics',
            tooltip: 'Toggle Render and Network Statistics',
            size: 'large',
            iconKey: 'toggleScriptPerformanceDockAction',
            activeWhen: (s) => Boolean(s.toggles.statistics),
          },
        ],
      },
    ],
  },
  {
    id: 'view',
    label: 'View',
    groups: [
      {
        id: 'view-camera',
        label: 'Camera',
        buttons: [
          {
            id: 'view-cam-explorer',
            command: 'ViewCameraExplorer',
            label: 'Explorer',
            tooltip: 'Explorer camera mode',
            size: 'small',
            iconKey: 'viewSelectorAction',
            activeWhen: (s) => s.cameraMode === 'explorer',
          },
          {
            id: 'view-cam-orbit',
            command: 'ViewCameraOrbit',
            label: 'Orbit',
            tooltip: 'Orbit camera mode',
            size: 'small',
            iconKey: 'advRotateAction',
            activeWhen: (s) => s.cameraMode === 'orbit',
          },
          {
            id: 'view-cam-pan',
            command: 'ViewCameraPan',
            label: 'Pan',
            tooltip: 'Pan camera mode',
            size: 'small',
            iconKey: 'advTranslateAction',
            activeWhen: (s) => s.cameraMode === 'pan',
          },
          {
            id: 'view-cam-zoom',
            command: 'CameraZoom',
            label: 'Zoom',
            tooltip: 'Zoom camera mode',
            size: 'small',
            iconKey: 'findAction',
            activeWhen: (s) => s.cameraMode === 'zoom',
          },
          {
            id: 'view-cam-focus',
            command: 'ViewCameraFocus',
            label: 'Focus',
            tooltip: 'Focus camera on selection (F)',
            size: 'small',
            iconKey: 'viewOutlinesAction',
            requiresSelection: true,
            activeWhen: (s) => s.cameraMode === 'focus',
          },
          {
            id: 'view-cam-framing',
            command: 'ViewCameraFrameAll',
            label: 'Framing',
            tooltip: 'Frame entire scene in viewport',
            size: 'small',
            iconKey: 'viewBoundingBoxesAction',
          },
          {
            id: 'view-cam-reset',
            command: 'CameraReset',
            label: 'Reset',
            tooltip: 'Reset camera to default view',
            size: 'small',
            iconKey: 'viewSelectorAction',
          },
          {
            id: 'view-cam-projection',
            command: 'ViewProjectionToggle',
            label: 'Ortho',
            tooltip: 'Toggle Perspective / Orthographic camera projection',
            size: 'small',
            iconKey: 'viewBothAction',
            activeWhen: (s) => s.projection === 'orthographic',
          },
        ],
      },
      {
        id: 'view-panels',
        label: 'Show',
        buttons: [
          {
            id: 'view-explorer',
            command: 'ViewExplorer',
            label: 'Explorer',
            tooltip: 'Toggle Explorer panel',
            size: 'large',
            iconKey: 'toggleObjectExplorerDockAction',
            activeWhen: (s) => Boolean(s.docks.explorer),
          },
          {
            id: 'view-properties',
            command: 'ViewProperties',
            label: 'Properties',
            tooltip: 'Toggle Properties panel',
            size: 'large',
            iconKey: 'togglePropertiesDockAction',
            activeWhen: (s) => Boolean(s.docks.properties),
          },
          {
            id: 'view-toolbox',
            command: 'ViewToolbox',
            label: 'Toolbox',
            tooltip: 'Toggle Toolbox panel',
            size: 'large',
            iconKey: 'luaToolboxAction',
            activeWhen: (s) => Boolean(s.docks.toolbox),
          },
          {
            id: 'view-output',
            command: 'ViewOutput',
            label: 'Output',
            tooltip: 'Toggle Output panel',
            size: 'small',
            iconKey: 'toggleOutputWindowDockAction',
            activeWhen: (s) => Boolean(s.docks.output),
          },
          {
            id: 'view-script-editor',
            command: 'ViewScriptEditor',
            label: 'Script Editor',
            tooltip: 'Toggle Script Editor',
            size: 'small',
            iconKey: 'ScriptLargeAction',
            activeWhen: (s) => Boolean(s.docks.scriptEditor),
          },
          {
            id: 'view-asset-editor',
            command: 'ViewAssetManager',
            label: 'Asset Editor',
            tooltip: 'Toggle Asset Manager',
            size: 'small',
            iconKey: 'toggleAssetManagerDockAction',
            activeWhen: (s) => Boolean(s.docks.assetEditor),
          },
          {
            id: 'view-drafts',
            command: 'toggleDraftsDockAction',
            label: 'Drafts',
            tooltip: 'Toggle Drafts dock panel',
            size: 'small',
            iconKey: 'toggleDraftsDockAction',
            activeWhen: (s) => Boolean(s.docks.drafts),
          },
          {
            id: 'view-tag-editor',
            command: 'toggleTagEditorDockAction',
            label: 'Tag Editor',
            tooltip: 'Toggle CollectionService Tag Editor',
            size: 'small',
            iconKey: 'toggleTagEditorDockAction',
            activeWhen: (s) => Boolean(s.docks.tagEditor),
          },
          {
            id: 'view-code-snippets',
            command: 'toggleCodeSnippetsDockAction',
            label: 'Snippets',
            tooltip: 'Toggle Code Snippets dock panel',
            size: 'small',
            iconKey: 'toggleCodeSnippetsDockAction',
          },
        ],
      },
      {
        id: 'view-advanced',
        label: 'Advanced',
        buttons: [
          {
            id: 'view-adv-lighting',
            command: 'ViewAdvancedLighting',
            args: 'lighting',
            label: 'Lighting',
            tooltip: 'Configure Lighting service',
            size: 'small',
            classSprite: 'Lighting',
            activeWhen: (s) => s.lighting.lighting,
          },
          {
            id: 'view-adv-materials',
            command: 'ViewAdvancedMaterials',
            args: 'materials',
            label: 'Materials',
            tooltip: 'Configure MaterialService',
            size: 'small',
            classSprite: 'MaterialService',
            activeWhen: (s) => s.lighting.materials,
          },
          {
            id: 'view-adv-terrain',
            command: 'ViewAdvancedTerrain',
            args: 'terrain',
            label: 'Terrain',
            tooltip: 'Open Terrain Editor',
            size: 'small',
            iconKey: 'toggleTerrainToolsDockAction',
            activeWhen: (s) => s.lighting.terrain,
          },
          {
            id: 'view-adv-fog',
            command: 'ViewAdvancedFog',
            args: 'fog',
            label: 'Fog',
            tooltip: 'Configure Lighting fog',
            size: 'small',
            iconKey: 'Smoke',
            activeWhen: (s) => s.lighting.fog,
          },
          {
            id: 'view-adv-bloom',
            command: 'ViewAdvancedBloom',
            args: 'bloom',
            label: 'Bloom',
            tooltip: 'Configure BloomEffect',
            size: 'small',
            classSprite: 'BloomEffect',
            activeWhen: (s) => s.lighting.bloom,
          },
          {
            id: 'view-adv-shadowmap',
            command: 'ViewAdvancedShadowMap',
            args: 'shadowmap',
            label: 'ShadowMap',
            tooltip: 'Configure ShadowMap lighting technology',
            size: 'small',
            iconKey: 'SpotLight',
            activeWhen: (s) => s.lighting.shadowmap,
          },
          {
            id: 'view-adv-atmosphere',
            command: 'ViewAdvancedAtmosphere',
            args: 'atmosphere',
            label: 'Atmosphere',
            tooltip: 'Configure Atmosphere',
            size: 'small',
            classSprite: 'Atmosphere',
            activeWhen: (s) => s.lighting.atmosphere,
          },
          {
            id: 'view-adv-clouds',
            command: 'InsertObject',
            args: { className: 'Clouds' },
            label: 'Clouds',
            tooltip: 'Insert volumetric Clouds under Terrain',
            size: 'small',
            classSprite: 'Clouds',
          },
          {
            id: 'view-adv-colorcorr',
            command: 'ViewAdvancedColorCorrection',
            args: 'colorCorrection',
            label: 'ColorCorrection',
            tooltip: 'Configure ColorCorrectionEffect',
            size: 'small',
            classSprite: 'ColorCorrectionEffect',
            activeWhen: (s) => s.lighting.colorCorrection,
          },
          {
            id: 'view-adv-dof',
            command: 'ViewAdvancedDepthOfField',
            args: 'depthOfField',
            label: 'DepthOfField',
            tooltip: 'Configure DepthOfFieldEffect',
            size: 'small',
            classSprite: 'DepthOfFieldEffect',
            activeWhen: (s) => s.lighting.depthOfField,
          },
          {
            id: 'view-adv-sunrays',
            command: 'ViewAdvancedSunRays',
            args: 'sunRays',
            label: 'SunRays',
            tooltip: 'Configure SunRaysEffect',
            size: 'small',
            classSprite: 'SunRaysEffect',
            activeWhen: (s) => s.lighting.sunRays,
          },
        ],
      },
      {
        id: 'view-display',
        label: 'Display',
        buttons: [
          {
            id: 'view-game-view',
            command: 'ViewGameView',
            label: 'Game View',
            tooltip: 'Toggle Game View',
            size: 'large',
            iconKey: 'switchWindowsMenu',
            activeWhen: (s) => Boolean(s.toggles.gameView),
          },
          {
            id: 'view-toolbar',
            command: 'ViewToolbar',
            label: 'Toolbar',
            tooltip: 'Toggle viewport toolbar',
            size: 'small',
            iconKey: 'toggleUIMenuAction',
            activeWhen: (s) => Boolean(s.toggles.toolbar),
          },
          {
            id: 'view-topbar',
            command: 'ViewTopbar',
            label: 'Topbar',
            tooltip: 'Toggle Roblox topbar preview',
            size: 'small',
            iconKey: 'createScreenGuiAction',
            activeWhen: (s) => Boolean(s.toggles.topbar),
          },
          {
            id: 'view-wireframe',
            command: 'ViewWireframe',
            label: 'Wireframe',
            tooltip: 'Toggle wireframe rendering (Ctrl+Shift+W)',
            size: 'small',
            iconKey: 'toggleWireframeRenderingAction',
            activeWhen: (s) => Boolean(s.toggles.wireframe),
          },
          {
            id: 'view-grid',
            command: 'ViewShowGrid',
            label: 'Grid',
            tooltip: 'Toggle 3D viewport grid',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => Boolean(s.toggles.showGrid),
          },
          {
            id: 'view-grid-2',
            command: 'gridSizeToTwoAction',
            label: 'Grid 2',
            tooltip: 'Set 3D grid size to 2 studs',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.gridSize === 2,
          },
          {
            id: 'view-grid-4',
            command: 'gridSizeToFourAction',
            label: 'Grid 4',
            tooltip: 'Set 3D grid size to 4 studs',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.gridSize === 4,
          },
          {
            id: 'view-grid-16',
            command: 'gridSizeToSixteenAction',
            label: 'Grid 16',
            tooltip: 'Set 3D grid size to 16 studs',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.gridSize === 16,
          },
          {
            id: 'view-grid-material',
            command: 'toggleGridMaterialAction',
            label: 'Grid Material',
            tooltip: 'Toggle grid material overlay',
            size: 'small',
            iconKey: 'toggleGridMaterialAction',
            activeWhen: (s) => Boolean(s.toggles.gridMaterial),
          },
          {
            id: 'view-bounding-boxes',
            command: 'DEPRECATED_toggleBoundingBoxVisibilityAction',
            label: 'Bounding Boxes',
            tooltip: 'Toggle 3D selection bounding boxes overlay',
            size: 'small',
            iconKey: 'viewBoundingBoxesAction',
            activeWhen: (s) => Boolean(s.toggles.showBoundingBoxes),
          },
          {
            id: 'view-selector',
            command: 'viewSelectorAction',
            label: 'View Selector',
            tooltip: 'Toggle 3D View Selector cube',
            size: 'small',
            iconKey: 'viewSelectorAction',
            activeWhen: (s) => Boolean(s.toggles.viewSelector),
          },
          {
            id: 'view-ui-visibility',
            command: 'toggleUIVisibilityAction',
            label: 'UI Visibility',
            tooltip: 'Toggle StarterGui overlay visibility in viewport',
            size: 'small',
            iconKey: 'toggleUIVisibilityAction',
            activeWhen: (s) => Boolean(s.toggles.uiVisible),
          },
          {
            id: 'view-global-wind',
            command: 'toggleGlobalWindControlDockAction',
            label: 'Global Wind',
            tooltip: 'Toggle Global Wind control panel',
            size: 'small',
            iconKey: 'toggleGlobalWindControlDockAction',
            activeWhen: (s) => Boolean(s.toggles.showGlobalWind),
          },
          {
            id: 'view-screenshot',
            command: 'screenShotAction',
            label: 'Screenshot',
            tooltip: 'Capture viewport screenshot',
            size: 'small',
            iconKey: 'screenShotAction',
          },
          {
            id: 'view-reset-layout',
            command: 'ViewResetLayout',
            label: 'Reset Layout',
            tooltip: 'Reset Studio dock layout to defaults',
            size: 'small',
            iconKey: 'layoutMenu',
          },
          {
            id: 'view-fullscreen',
            command: 'ViewFullScreen',
            label: 'Full Screen',
            tooltip: 'Toggle Full Screen (F11)',
            size: 'large',
            iconKey: 'actionFullScreen',
            activeWhen: (s) => Boolean(s.toggles.fullScreen),
          },
        ],
      },
    ],
  },
  {
    id: 'plugins',
    label: 'Plugins',
    groups: [
      {
        id: 'plugins-tools',
        label: 'Tools',
        buttons: [
          {
            id: 'plugins-manager',
            command: 'PluginsManage',
            label: 'Plugin Manager',
            tooltip: 'Manage installed Studio plugins',
            size: 'large',
            iconKey: 'managePluginsAction',
          },
          {
            id: 'plugins-store',
            command: 'PluginsStore',
            label: 'Store',
            tooltip: 'Browse Creator Store plugins',
            size: 'large',
            iconKey: 'luaToolboxAction',
          },
          {
            id: 'plugins-activity',
            command: 'PluginsStudioActivity',
            label: 'Roblox Studio Activity',
            tooltip: 'Inspect plugin and Studio activity',
            size: 'large',
            iconKey: 'toggleDiagnosticsDockAction',
          },
          {
            id: 'plugins-get',
            command: 'PluginsGetPlugins',
            label: 'Get Plugins',
            tooltip: 'Find and install plugins',
            size: 'large',
            iconKey: 'insertModelAction',
          },
        ],
      },
      {
        id: 'plugins-dev',
        label: 'Development',
        buttons: [
          {
            id: 'plugins-folder',
            command: 'PluginsOpenFolder',
            label: 'Plugins Folder',
            tooltip: 'Open local plugins folder',
            size: 'large',
            iconKey: 'openPluginsFolderAction',
          },
          {
            id: 'plugins-cmdbar',
            command: 'ViewCommandBar',
            label: 'Command Bar',
            tooltip: 'Toggle Luau Command Bar',
            size: 'large',
            iconKey: 'viewCommandBarAction',
            activeWhen: (s) => Boolean(s.docks.commandBar),
          },
          {
            id: 'plugins-run-script',
            command: 'PluginsRunScript',
            label: 'Run Script',
            tooltip: 'Execute local Luau script file',
            size: 'small',
            iconKey: 'executeScriptAction',
          },
          {
            id: 'plugins-analysis',
            command: 'ViewScriptAnalysis',
            label: 'Script Analysis',
            tooltip: 'Toggle Script Analysis panel',
            size: 'small',
            iconKey: 'toggleScriptAnalysisDockAction',
            activeWhen: (s) => Boolean(s.docks.scriptAnalysis),
          },
          {
            id: 'plugins-publish-plugin',
            command: 'publishAsPluginAction',
            label: 'Publish Plugin',
            tooltip: 'Save or publish selected model/script as a local plugin',
            size: 'small',
            iconPath16: '/studio-icons/file_publish.png',
            requiresSelection: true,
          },
        ],
      },
    ],
  },
  {
    id: 'settings',
    label: 'Settings',
    groups: [
      {
        id: 'settings-general',
        label: 'General',
        buttons: [
          {
            id: 'settings-clipboard',
            command: 'SettingsOpenClipboard',
            label: 'Clipboard',
            tooltip: 'Clipboard and paste settings',
            size: 'large',
            iconKey: 'pasteAction',
          },
          {
            id: 'settings-studio',
            command: 'SettingsOpenStudio',
            label: 'Studio',
            tooltip: 'General Studio preferences',
            size: 'large',
            iconPath32: '/studio-icons/file_studiosettings.png',
            iconPath16: '/studio-icons/file_studiosettings.png',
          },
          {
            id: 'settings-script-editor',
            command: 'SettingsOpenScriptEditor',
            label: 'Script Editor',
            tooltip: 'Script Editor font, tabs, and linting settings',
            size: 'large',
            iconKey: 'toggleScriptAnalysisDockAction',
          },
          {
            id: 'settings-theme',
            command: 'SettingsThemeToggle',
            label: 'Theme',
            tooltip: 'Switch between Light and Dark Studio theme',
            size: 'large',
            iconKey: 'actionColorSelector',
            activeWhen: (s) => s.theme === 'dark',
          },
        ],
      },
      {
        id: 'settings-workspace',
        label: 'Workspace',
        buttons: [
          {
            id: 'settings-avatar',
            command: 'SettingsOpenAvatar',
            label: 'Avatar',
            tooltip: 'Avatar type, scaling, and animation settings',
            size: 'large',
            iconKey: 'rigBuilderAction',
          },
          {
            id: 'settings-editor',
            command: 'SettingsOpenEditor',
            label: 'Editor',
            tooltip: 'Viewport, grid, and gizmo editor settings',
            size: 'large',
            iconKey: 'Transform',
          },
          {
            id: 'settings-beta',
            command: 'SettingsOpenBetaFeatures',
            label: 'Studio Beta Features',
            tooltip: 'Enable or disable Studio Beta Features',
            size: 'large',
            iconPath32: '/studio-icons/file_betafeatures.png',
            iconPath16: '/studio-icons/file_betafeatures.png',
          },
          {
            id: 'settings-language',
            command: 'SettingsOpenLanguage',
            label: 'Language',
            tooltip: 'Studio display language and localization settings',
            size: 'large',
            classSprite: 'LocalizationService',
          },
        ],
      },
      {
        id: 'settings-access',
        label: 'Access & Network',
        buttons: [
          {
            id: 'settings-people',
            command: 'SettingsOpenPeople',
            label: 'People',
            tooltip: 'Manage collaborators and permissions',
            size: 'large',
            iconKey: 'toggleTeamCreateDockAction',
          },
          {
            id: 'settings-security',
            command: 'SettingsOpenSecurity',
            label: 'Security',
            tooltip: 'HTTP requests, API services, and security settings',
            size: 'large',
            iconKey: 'lockAction',
          },
          {
            id: 'settings-network',
            command: 'SettingsOpenNetwork',
            label: 'Network',
            tooltip: 'Replication, physics sender, and network diagnostics',
            size: 'large',
            classSprite: 'NetworkServer',
          },
          {
            id: 'settings-studio-access',
            command: 'SettingsOpenStudioAccess',
            label: 'Studio Access',
            tooltip: 'Configure Studio access to API services',
            size: 'large',
            iconKey: 'luaGameSettingsAction',
          },
        ],
      },
    ],
  },
];

export const STUDIO_CONTEXTUAL_TABS: RibbonTabDef[] = [
  {
    id: 'script',
    label: 'Script',
    contextual: 'script',
    visibleWhen: (s) =>
      Boolean(s.activeScriptPath) || Boolean(s.docks.scriptEditor) || s.contextualTab === 'script',
    groups: [
      {
        id: 'script-clipboard',
        label: 'Clipboard',
        buttons: [
          {
            id: 'script-paste',
            command: 'EditPaste',
            label: 'Paste',
            tooltip: 'Paste (Ctrl+V)',
            size: 'large',
            iconKey: 'pasteAction',
          },
          {
            id: 'script-cut',
            command: 'EditCut',
            label: 'Cut',
            tooltip: 'Cut selection (Ctrl+X)',
            size: 'small',
            iconKey: 'cutAction',
          },
          {
            id: 'script-copy',
            command: 'EditCopy',
            label: 'Copy',
            tooltip: 'Copy selection (Ctrl+C)',
            size: 'small',
            iconKey: 'copyAction',
          },
        ],
      },
      {
        id: 'script-navigate',
        label: 'Navigate',
        buttons: [
          {
            id: 'script-find',
            command: 'ScriptFind',
            label: 'Find',
            tooltip: 'Find in script (Ctrl+F)',
            size: 'large',
            iconKey: 'findAction',
          },
          {
            id: 'script-find-all',
            command: 'ScriptFindAll',
            label: 'Find All',
            tooltip: 'Find / Replace in all scripts (Ctrl+Shift+F)',
            size: 'large',
            iconKey: 'toggleFindReplaceWidgetAction',
          },
          {
            id: 'script-goto-def',
            command: 'ScriptGoToDefinition',
            label: 'Go To Def',
            tooltip: 'Go to Declaration (F12)',
            size: 'small',
            iconKey: 'INVOKESYMBOLS_ScriptingCmd',
          },
          {
            id: 'script-bookmark',
            command: 'ObjectBookmark',
            label: 'Bookmark',
            tooltip: 'Toggle bookmark on selected instance/script',
            size: 'small',
            iconKey: 'toggleCodeSnippetsDockAction',
          },
        ],
      },
      {
        id: 'script-edit',
        label: 'Edit',
        buttons: [
          {
            id: 'script-comment',
            command: 'ScriptToggleComment',
            label: 'Comment',
            tooltip: 'Toggle line comment (Ctrl+/)',
            size: 'small',
            iconKey: 'createTextBoxAction',
          },
          {
            id: 'script-indent',
            command: 'INDENT_ScriptingCmd',
            label: 'Indent',
            tooltip: 'Indent selected lines (Tab)',
            size: 'small',
            iconKey: 'goToNextScriptLocation',
          },
          {
            id: 'script-unindent',
            command: 'UNINDENT_ScriptingCmd',
            label: 'Unindent',
            tooltip: 'Unindent selected lines (Shift+Tab)',
            size: 'small',
            iconKey: 'goToPreviousScriptLocation',
          },
          {
            id: 'script-fold-all',
            command: 'FOLDALL_ScriptingCmd',
            label: 'Fold All',
            tooltip: 'Collapse all code folds',
            size: 'small',
            iconKey: 'goToPreviousHunkAction',
          },
          {
            id: 'script-unfold-all',
            command: 'UNFOLDALL_ScriptingCmd',
            label: 'Unfold All',
            tooltip: 'Expand all code folds',
            size: 'small',
            iconKey: 'goToNextHunkAction',
          },
          {
            id: 'script-reload',
            command: 'RELOADSCRIPT_ScriptingCmd',
            label: 'Reload',
            tooltip: 'Reload script from source',
            size: 'small',
            iconKey: 'simulationResumeActionV2',
          },
        ],
      },
      {
        id: 'script-format',
        label: 'Format',
        buttons: [
          {
            id: 'script-format-doc',
            command: 'ScriptFormatDocument',
            label: 'Format Doc',
            tooltip: 'Format entire Luau document (Alt+Shift+F)',
            size: 'large',
            iconKey: 'FORMATALL_ScriptingCmd',
          },
          {
            id: 'script-format-sel',
            command: 'FORMATSEL_ScriptingCmd',
            label: 'Format Sel',
            tooltip: 'Format selected Luau lines',
            size: 'small',
            iconKey: 'FORMATSEL_ScriptingCmd',
          },
          {
            id: 'script-word-wrap',
            command: 'toggleWordWrapAction',
            label: 'Word Wrap',
            tooltip: 'Toggle Script Editor word wrap',
            size: 'small',
            iconKey: 'formatSelectionActionMenu',
            activeWhen: (s) => Boolean(s.toggles.wordWrap),
          },
          {
            id: 'script-whitespace',
            command: 'toggleWhitespaceAction',
            label: 'Whitespace',
            tooltip: 'Toggle visible whitespace characters',
            size: 'small',
            iconKey: 'GOTOLINE_ScriptingCmd',
            activeWhen: (s) => Boolean(s.toggles.showWhitespace),
          },
        ],
      },
      {
        id: 'script-actions',
        label: 'Script Actions',
        buttons: [
          {
            id: 'script-run',
            command: 'ScriptRun',
            label: 'Run Script',
            tooltip: 'Execute current Luau script',
            size: 'large',
            iconKey: 'executeScriptAction',
          },
          {
            id: 'script-analysis',
            command: 'ViewScriptAnalysis',
            label: 'Analysis',
            tooltip: 'Toggle Script Analysis diagnostics',
            size: 'large',
            iconKey: 'toggleScriptAnalysisDockAction',
            activeWhen: (s) => Boolean(s.docks.scriptAnalysis),
          },
        ],
      },
      {
        id: 'script-debugger',
        label: 'Debugger',
        buttons: [
          {
            id: 'script-step-into',
            command: 'stepIntoActionV2',
            label: 'Step Into',
            tooltip: 'Step into function call (F11)',
            size: 'small',
            iconKey: 'stepIntoActionV2',
            simRole: 'step',
          },
          {
            id: 'script-step-over',
            command: 'stepOverActionV2',
            label: 'Step Over',
            tooltip: 'Step over statement (F10)',
            size: 'small',
            iconKey: 'stepOverActionV2',
            simRole: 'step',
          },
          {
            id: 'script-step-out',
            command: 'stepOutActionV2',
            label: 'Step Out',
            tooltip: 'Step out of current function (Shift+F11)',
            size: 'small',
            iconKey: 'stepOutActionV2',
            simRole: 'step',
          },
          {
            id: 'script-toggle-breakpoint',
            command: 'toggleBreakpointAction',
            label: 'Breakpoint',
            tooltip: 'Toggle breakpoint on current line (F9)',
            size: 'small',
            iconKey: 'breakpointsDockWidgetActionV2',
          },
          {
            id: 'script-breakpoints',
            command: 'breakpointsDockWidgetActionV2',
            label: 'Breakpoints',
            tooltip: 'Toggle Breakpoints debugger window',
            size: 'small',
            iconKey: 'breakpointsDockWidgetActionV2',
          },
          {
            id: 'script-callstack',
            command: 'callStackDockWidgetActionV2',
            label: 'Call Stack',
            tooltip: 'Toggle Call Stack debugger window',
            size: 'small',
            iconKey: 'callStackDockWidgetActionV2',
          },
          {
            id: 'script-watch',
            command: 'watchDockWidgetActionV2',
            label: 'Watch',
            tooltip: 'Toggle Watch debugger window',
            size: 'small',
            iconKey: 'watchDockWidgetActionV2',
          },
        ],
      },
    ],
  },
  {
    id: 'ui',
    label: 'UI',
    contextual: 'ui',
    visibleWhen: (s) => s.contextualTab === 'ui' || s.selectedGui || Boolean(s.toggles.uiTest),
    groups: [
      {
        id: 'ui-containers',
        label: 'Containers',
        buttons: [
          {
            id: 'ui-screen-gui',
            command: 'InsertObject',
            args: { className: 'ScreenGui' },
            label: 'ScreenGui',
            tooltip: 'Insert ScreenGui container',
            size: 'large',
            iconKey: 'createScreenGuiAction',
          },
          {
            id: 'ui-frame',
            command: 'InsertObject',
            args: { className: 'Frame' },
            label: 'Frame',
            tooltip: 'Insert Frame UI element',
            size: 'large',
            iconKey: 'createFrameAction',
          },
          {
            id: 'ui-scrolling-frame',
            command: 'InsertObject',
            args: { className: 'ScrollingFrame' },
            label: 'ScrollingFrame',
            tooltip: 'Insert ScrollingFrame UI element',
            size: 'large',
            iconKey: 'createScrollingFrameAction',
          },
          {
            id: 'ui-canvas-group',
            command: 'InsertObject',
            args: { className: 'CanvasGroup' },
            label: 'CanvasGroup',
            tooltip: 'Insert CanvasGroup composited UI container',
            size: 'small',
            classSprite: 'CanvasGroup',
          },
          {
            id: 'ui-viewport-frame',
            command: 'InsertObject',
            args: { className: 'ViewportFrame' },
            label: 'ViewportFrame',
            tooltip: 'Insert ViewportFrame 3D UI container',
            size: 'small',
            classSprite: 'ViewportFrame',
          },
          {
            id: 'ui-billboard-gui',
            command: 'InsertObject',
            args: { className: 'BillboardGui' },
            label: 'BillboardGui',
            tooltip: 'Insert 3D BillboardGui container',
            size: 'small',
            classSprite: 'BillboardGui',
          },
          {
            id: 'ui-surface-gui',
            command: 'InsertObject',
            args: { className: 'SurfaceGui' },
            label: 'SurfaceGui',
            tooltip: 'Insert 3D SurfaceGui container',
            size: 'small',
            classSprite: 'SurfaceGui',
          },
        ],
      },
      {
        id: 'ui-elements',
        label: 'Elements',
        buttons: [
          {
            id: 'ui-text-label',
            command: 'InsertObject',
            args: { className: 'TextLabel' },
            label: 'TextLabel',
            tooltip: 'Insert TextLabel UI element',
            size: 'large',
            iconKey: 'createTextLabelAction',
          },
          {
            id: 'ui-text-button',
            command: 'InsertObject',
            args: { className: 'TextButton' },
            label: 'TextButton',
            tooltip: 'Insert TextButton UI element',
            size: 'large',
            iconKey: 'createTextButtonAction',
          },
          {
            id: 'ui-text-box',
            command: 'InsertObject',
            args: { className: 'TextBox' },
            label: 'TextBox',
            tooltip: 'Insert TextBox UI input',
            size: 'large',
            iconKey: 'createTextBoxAction',
          },
          {
            id: 'ui-image-label',
            command: 'InsertObject',
            args: { className: 'ImageLabel' },
            label: 'ImageLabel',
            tooltip: 'Insert ImageLabel UI element',
            size: 'large',
            iconKey: 'createImageLabelAction',
          },
          {
            id: 'ui-image-button',
            command: 'InsertObject',
            args: { className: 'ImageButton' },
            label: 'ImageButton',
            tooltip: 'Insert ImageButton UI element',
            size: 'large',
            iconKey: 'createImageButtonAction',
          },
        ],
      },
      {
        id: 'ui-modifiers',
        label: 'Layout & Style',
        buttons: [
          {
            id: 'ui-corner',
            command: 'InsertObject',
            args: { className: 'UICorner' },
            label: 'UICorner',
            tooltip: 'Insert UICorner rounded-corner modifier',
            size: 'small',
            classSprite: 'UICorner',
          },
          {
            id: 'ui-stroke',
            command: 'InsertObject',
            args: { className: 'UIStroke' },
            label: 'UIStroke',
            tooltip: 'Insert UIStroke border modifier',
            size: 'small',
            classSprite: 'UIStroke',
          },
          {
            id: 'ui-list-layout',
            command: 'InsertObject',
            args: { className: 'UIListLayout' },
            label: 'UIListLayout',
            tooltip: 'Insert UIListLayout automatic layout',
            size: 'small',
            classSprite: 'UIListLayout',
          },
          {
            id: 'ui-padding',
            command: 'InsertObject',
            args: { className: 'UIPadding' },
            label: 'UIPadding',
            tooltip: 'Insert UIPadding spacing modifier',
            size: 'small',
            classSprite: 'UIPadding',
          },
          {
            id: 'ui-grid-layout',
            command: 'InsertObject',
            args: { className: 'UIGridLayout' },
            label: 'UIGridLayout',
            tooltip: 'Insert UIGridLayout grid layout',
            size: 'small',
            classSprite: 'UIGridLayout',
          },
          {
            id: 'ui-gradient',
            command: 'InsertObject',
            args: { className: 'UIGradient' },
            label: 'UIGradient',
            tooltip: 'Insert UIGradient color/transparency gradient',
            size: 'small',
            classSprite: 'UIGradient',
          },
          {
            id: 'ui-aspect-ratio',
            command: 'InsertObject',
            args: { className: 'UIAspectRatioConstraint' },
            label: 'AspectRatio',
            tooltip: 'Insert UIAspectRatioConstraint',
            size: 'small',
            classSprite: 'UIAspectRatioConstraint',
          },
          {
            id: 'ui-toggle-visibility',
            command: 'toggleUIVisibilityAction',
            label: 'UI Visibility',
            tooltip: 'Toggle StarterGui overlay visibility',
            size: 'small',
            iconKey: 'toggleUIVisibilityAction',
            activeWhen: (s) => Boolean(s.toggles.uiVisible),
          },
        ],
      },
    ],
  },
];

export interface StudioRibbonItemSummary {
  id: string;
  tab: string;
  group: string;
  command: string;
  label: string;
  tooltip: string;
  size: 'large' | 'small';
}

export const STUDIO_RIBBON_ITEMS: StudioRibbonItemSummary[] = [
  ...STUDIO_RIBBON_TABS,
  ...STUDIO_CONTEXTUAL_TABS,
].flatMap((tab) =>
  tab.groups.flatMap((grp) =>
    grp.buttons.map((btn) => ({
      id: btn.id,
      tab: tab.id,
      group: grp.id,
      command: btn.command,
      label: btn.label,
      tooltip: btn.tooltip,
      size: btn.size,
    }))
  )
);

export interface StudioRibbonParitySummary {
  primaryTabs: number;
  contextualTabs: number;
  totalGroups: number;
  totalButtons: number;
  uniqueCommands: number;
  qabButtons: number;
}

export function getRibbonParitySummary(): StudioRibbonParitySummary {
  const all = [...STUDIO_RIBBON_TABS, ...STUDIO_CONTEXTUAL_TABS];
  const cmds = new Set<string>();
  let totalGroups = 0;
  let totalButtons = 0;
  for (const tab of all) {
    totalGroups += tab.groups.length;
    for (const grp of tab.groups) {
      totalButtons += grp.buttons.length;
      for (const btn of grp.buttons) {
        cmds.add(btn.command);
      }
    }
  }
  for (const qb of QAB_BUTTONS) {
    cmds.add(qb.command);
  }
  return {
    primaryTabs: STUDIO_RIBBON_TABS.length,
    contextualTabs: STUDIO_CONTEXTUAL_TABS.length,
    totalGroups,
    totalButtons,
    uniqueCommands: cmds.size,
    qabButtons: QAB_BUTTONS.length,
  };
}

function escapeHtml(s: string): string {
  return String(s)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function readStudioSetting(
  s: Record<string, unknown>,
  key: string
): string | boolean | number | undefined {
  const settingsObj = s.settings;
  if (settingsObj && typeof settingsObj === 'object' && !Array.isArray(settingsObj)) {
    const val = (settingsObj as Record<string, unknown>)[key];
    if (typeof val === 'boolean' || typeof val === 'number' || typeof val === 'string') {
      return val;
    }
  }
  const arr = s.studioSettings;
  if (Array.isArray(arr)) {
    for (const item of arr) {
      if (item && typeof item === 'object' && (item as { key?: unknown }).key === key) {
        const val = (item as { value?: unknown }).value;
        if (typeof val === 'boolean' || typeof val === 'number' || typeof val === 'string') {
          return val;
        }
      }
    }
  }
  return undefined;
}

function parseBoolFallback(val: unknown, fallback: boolean): boolean {
  if (typeof val === 'boolean') return val;
  if (typeof val === 'string') {
    const v = val.trim().toLowerCase();
    if (v === 'true' || v === '1') return true;
    if (v === 'false' || v === '0') return false;
  }
  if (typeof val === 'number') return val !== 0;
  return fallback;
}

function normalizeState(
  raw: Record<string, unknown> | undefined,
  doc?: Document | null
): NormalizedState {
  const s = raw || {};
  const activeDoc = doc ?? (typeof document !== 'undefined' ? document : null);

  let selectionCount = 0;
  if (typeof s.selectionCount === 'number' && Number.isFinite(s.selectionCount)) {
    selectionCount = Math.max(0, Math.floor(s.selectionCount));
  } else if (Array.isArray(s.selectedIds)) {
    selectionCount = s.selectedIds.length;
  } else if (s.selectedIds instanceof Set) {
    selectionCount = s.selectedIds.size;
  } else if (Array.isArray(s.selection)) {
    selectionCount = s.selection.length;
  } else if (s.selection instanceof Set) {
    selectionCount = s.selection.size;
  } else if (typeof s.selectedId === 'number' && s.selectedId > 0) {
    selectionCount = 1;
  }

  let playState: PlayState = 'stopped';
  if (typeof s.playState === 'string') {
    const p = s.playState.toLowerCase();
    if (p === 'playing' || p === 'paused' || p === 'server' || p === 'client' || p === 'stopped') {
      playState = p;
    } else if (p === 'running') {
      playState = 'playing';
    }
  } else if (typeof s.runState === 'number') {
    if (s.runState === 2) playState = 'paused';
    else if (s.runState === 1) playState = 'playing';
    else playState = 'stopped';
  } else if (s.paused === true) {
    playState = 'paused';
  } else if (s.running === true || s.isPlaying === true) {
    playState = 'playing';
  }

  const cameraMode =
    typeof s.cameraMode === 'string' && s.cameraMode.trim()
      ? s.cameraMode.trim().toLowerCase()
      : 'orbit';

  const projection =
    typeof s.projection === 'string' && s.projection.trim().toLowerCase() === 'orthographic'
      ? 'orthographic'
      : 'perspective';

  let theme: 'light' | 'dark' = 'dark';
  if (s.theme === 'dark' || s.theme === 'light') {
    theme = s.theme;
  } else if (activeDoc) {
    const dt = activeDoc.documentElement.dataset.studioTheme;
    if (dt === 'dark' || dt === 'light') theme = dt;
  }

  let activeTool = 'select';
  if (typeof s.tool === 'string' && s.tool.trim()) {
    activeTool = s.tool.trim().toLowerCase();
  } else if (typeof s.activeTool === 'string' && s.activeTool.trim()) {
    activeTool = s.activeTool.trim().toLowerCase();
  } else if (typeof s.gizmoTool === 'string' && s.gizmoTool.trim()) {
    activeTool = s.gizmoTool.trim().toLowerCase();
  } else if (typeof s.gizmoTool === 'number') {
    const map: Record<number, string> = { 0: 'select', 1: 'move', 2: 'scale', 3: 'rotate', 4: 'pivot' };
    activeTool = map[s.gizmoTool] || 'select';
  }
  if (activeTool === 'transform') {
    activeTool = 'pivot';
  }

  const docksRaw = (s.docks && typeof s.docks === 'object' ? s.docks : {}) as Record<string, unknown>;
  const docks: Record<string, boolean> = {
    explorer: Boolean(docksRaw.explorer ?? s.explorer ?? true),
    properties: Boolean(docksRaw.properties ?? s.properties ?? true),
    output: Boolean(docksRaw.output ?? s.output ?? true),
    commandBar: Boolean(docksRaw.commandBar ?? s.commandBar ?? false),
    toolbox: Boolean(docksRaw.toolbox ?? s.toolbox ?? false),
    scriptEditor: Boolean(docksRaw.scriptEditor ?? s.scriptEditor ?? false),
    assetEditor: Boolean(docksRaw.assetManager ?? docksRaw.assetEditor ?? s.assetManager ?? s.assetEditor ?? false),
    scriptAnalysis: Boolean(docksRaw.scriptAnalysis ?? s.scriptAnalysis ?? false),
    drafts: Boolean(docksRaw.drafts ?? s.drafts ?? false),
    tagEditor: Boolean(docksRaw.tagEditor ?? s.tagEditor ?? false),
  };

  const toggles: Record<string, boolean> = {
    gameView: Boolean(s.gameView ?? false),
    toolbar: Boolean(s.toolbar ?? true),
    topbar: Boolean(s.topbar ?? false),
    wireframe: parseBoolFallback(
      s.wireframe ?? s.wireframeRendering ?? readStudioSetting(s, 'wireframeRendering'),
      false
    ),
    showGrid: parseBoolFallback(s.showGrid ?? readStudioSetting(s, 'showGrid'), true),
    uiTest: parseBoolFallback(
      s.uiEmulator ?? s.uiTest ?? s.deviceEmulator ?? readStudioSetting(s, 'deviceEmulator'),
      false
    ),
    playerEmulator: parseBoolFallback(
      s.playerEmulator ?? readStudioSetting(s, 'playerEmulator'),
      false
    ),
    showGlobalWind: parseBoolFallback(
      s.showGlobalWind ?? readStudioSetting(s, 'showGlobalWind'),
      false
    ),
    muted: Boolean(s.muted ?? false),
    profiler: Boolean(s.profiler ?? false),
    performance: Boolean(s.performance ?? false),
    statistics: Boolean(s.statistics ?? false),
    anchored: Boolean(s.anchoredToggle ?? s.anchored ?? false),
    collisionCheck: parseBoolFallback(
      s.collisionCheck ?? s.collision ?? readStudioSetting(s, 'collisionCheck'),
      true
    ),
    joinSurfaces: parseBoolFallback(
      s.joinSurfaces ?? s.joints ?? readStudioSetting(s, 'joinSurfaces'),
      true
    ),
    showWelds: parseBoolFallback(s.showWelds ?? readStudioSetting(s, 'showWelds'), false),
    showConstraintDetails: parseBoolFallback(
      s.showConstraintDetails ?? readStudioSetting(s, 'showConstraintDetails'),
      false
    ),
    gridMaterial: parseBoolFallback(
      s.gridMaterial ?? readStudioSetting(s, 'gridMaterial'),
      false
    ),
    showBoundingBoxes: parseBoolFallback(
      s.showBoundingBoxes ?? s.showBoundingBox ?? readStudioSetting(s, 'showBoundingBoxes'),
      false
    ),
    snapRotate: parseBoolFallback(s.snapRotate ?? readStudioSetting(s, 'snapRotate'), true),
    localSpace: Boolean(s.localSpace ?? s.useLocalSpace ?? false),
    viewSelector: Boolean(s.viewSelector ?? true),
    uiVisible: parseBoolFallback(
      s.uiVisibility ?? s.uiVisible ?? readStudioSetting(s, 'uiVisibility'),
      true
    ),
    wordWrap: Boolean(s.wordWrap ?? false),
    showWhitespace: Boolean(s.showWhitespace ?? false),
    fullScreen: Boolean(
      s.fullScreen ?? (activeDoc ? Boolean(activeDoc.fullscreenElement) : false)
    ),
  };

  const lightingRaw = (s.lighting && typeof s.lighting === 'object' ? s.lighting : {}) as Record<string, unknown>;
  const lightingMode =
    typeof lightingRaw.mode === 'string' ? lightingRaw.mode.trim().toLowerCase() : 'shadowmap';
  const lighting = {
    mode: lightingMode,
    lighting: Boolean(lightingRaw.lighting ?? false),
    materials: Boolean(lightingRaw.materials ?? false),
    terrain: Boolean(lightingRaw.terrain ?? false),
    shadowmap:
      typeof lightingRaw.shadowmap === 'boolean'
        ? lightingRaw.shadowmap
        : lightingMode === 'shadowmap',
    fog: Boolean(lightingRaw.fog ?? false),
    bloom: Boolean(lightingRaw.bloom ?? false),
    atmosphere: Boolean(lightingRaw.atmosphere ?? false),
    colorCorrection: Boolean(lightingRaw.colorCorrection ?? false),
    depthOfField: Boolean(lightingRaw.depthOfField ?? false),
    sunRays: Boolean(lightingRaw.sunRays ?? false),
  };

  const canUndo =
    typeof s.canUndo === 'boolean'
      ? s.canUndo
      : typeof s.undoCount === 'number'
        ? s.undoCount > 0
        : true;
  const canRedo =
    typeof s.canRedo === 'boolean'
      ? s.canRedo
      : typeof s.redoCount === 'number'
        ? s.redoCount > 0
        : true;

  const ribbonDensity =
    typeof s.ribbonDensity === 'string' && s.ribbonDensity.trim().toLowerCase() === 'compact'
      ? 'compact'
      : 'normal';
  const ribbonLabels =
    typeof s.ribbonLabels === 'string' && s.ribbonLabels.trim().toLowerCase() === 'hidden'
      ? 'hidden'
      : 'visible';

  const rawGridSize = s.gridSize ?? readStudioSetting(s, 'moveIncrement');
  const parsedGridSize =
    typeof rawGridSize === 'number'
      ? rawGridSize
      : typeof rawGridSize === 'string'
        ? Number(rawGridSize)
        : 1;
  const gridSize = Number.isFinite(parsedGridSize) && parsedGridSize > 0 ? parsedGridSize : 1;

  return {
    selectionCount,
    playState,
    cameraMode,
    projection,
    theme,
    activeTool,
    canUndo,
    canRedo,
    dirty: Boolean(s.dirty ?? false),
    fileMenuOpen: Boolean(s.fileMenuOpen ?? false),
    snapToGrid: parseBoolFallback(s.snapToGrid ?? readStudioSetting(s, 'snapToGrid'), true),
    gridSize,
    ribbonNextGen: Boolean(s.ribbonNextGen ?? s.nextGenRibbon ?? false),
    ribbonDensity,
    ribbonLabels,
    ribbonCollapsed: Boolean(s.ribbonCollapsed ?? false),
    activeScriptPath: typeof s.activeScriptPath === 'string' ? s.activeScriptPath.trim() : '',
    contextualTab:
      typeof s.contextualTab === 'string' ? s.contextualTab.trim().toLowerCase() : '',
    selectedGui: Boolean(
      s.selectedGui ??
        (typeof s.selectedClass === 'string' &&
          /^(ScreenGui|BillboardGui|SurfaceGui|Frame|ScrollingFrame|TextLabel|TextButton|TextBox|ImageLabel|ImageButton|CanvasGroup|ViewportFrame|UI)/i.test(
            s.selectedClass.trim()
          ))
    ),
    docks,
    toggles,
    lighting,
  };
}

function resolveIconHtml(btn: RibbonButtonDef): string {
  const isSmall = btn.size === 'small';
  const px = isSmall ? 16 : 28;

  if (btn.classSprite) {
    const idx = ICON_MAP.classImages.indices[btn.classSprite] ?? ICON_MAP.classImages.indices.Part ?? 1;
    const tile = ICON_MAP.classImages.tileSize || 16;
    return `<span class="sr-sprite-16" style="background-position:-${idx * tile}px 0" aria-hidden="true"></span>`;
  }

  let src: string | undefined;
  if (isSmall) {
    src = btn.iconPath16;
    if (!src && btn.iconKey) {
      const entry = ICON_MAP.ribbon[btn.iconKey] || ICON_MAP.qab[btn.iconKey];
      src = entry?.icon16 || entry?.icon32;
    }
    if (!src) src = btn.iconPath32;
  } else {
    src = btn.iconPath32;
    if (!src && btn.iconKey) {
      const entry = ICON_MAP.ribbon[btn.iconKey] || ICON_MAP.qab[btn.iconKey];
      src = entry?.icon32 || entry?.icon16;
    }
    if (!src) src = btn.iconPath16;
  }

  if (!src) {
    src = isSmall ? '/studio-icons/ribbon_part_block_16.png' : '/studio-icons/ribbon_part_32.png';
  }
  return `<img src="${escapeHtml(src)}" width="${px}" height="${px}" alt="" draggable="false" />`;
}

function resolveQabIconUrl(iconKey: string): string {
  const entry = ICON_MAP.qab[iconKey] || ICON_MAP.ribbon[iconKey];
  return entry?.icon16 || entry?.icon32 || '/studio-icons/ribbon_part_block_16.png';
}

function isButtonDisabled(btn: RibbonButtonDef, s: NormalizedState): boolean {
  if (btn.requiresSelection && s.selectionCount <= 0) {
    return true;
  }
  if (btn.simRole === 'play') {
    return s.playState !== 'stopped' && s.playState !== 'paused';
  }
  if (btn.simRole === 'start') {
    return s.playState !== 'stopped';
  }
  if (btn.simRole === 'pause' || btn.simRole === 'stop' || btn.simRole === 'restart') {
    return s.playState === 'stopped';
  }
  if (btn.simRole === 'step') {
    return s.playState !== 'paused';
  }
  return false;
}

function formatPlayStateLabel(playState: PlayState): string {
  switch (playState) {
    case 'playing':
      return 'Playing';
    case 'paused':
      return 'Paused';
    case 'server':
      return 'Server';
    case 'client':
      return 'Client';
    default:
      return 'Editing';
  }
}

export function mountStudioRibbon(host: HTMLElement, api: StudioRibbonApi): StudioRibbonHandle {
  const doc = host.ownerDocument || document;
  // Take over the host cleanly without leaving duplicate ribbon markup behind.
  host.innerHTML = '';

  const root = doc.createElement('div');
  root.className = 'sr-root';
  root.setAttribute('data-studio-ribbon', 'true');
  host.appendChild(root);

  const allTabs = [...STUDIO_RIBBON_TABS, ...STUDIO_CONTEXTUAL_TABS];

  function getVisibleTabs(s: NormalizedState): RibbonTabDef[] {
    return allTabs.filter((t) => !t.visibleWhen || t.visibleWhen(s));
  }

  function resolveTabId(rawTab: unknown, tabs: RibbonTabDef[] = allTabs): string | null {
    if (typeof rawTab === 'string') {
      const requested = rawTab.trim().toLowerCase();
      const found = tabs.find((t) => t.id === requested || t.label.toLowerCase() === requested);
      return found ? found.id : null;
    }
    if (typeof rawTab === 'number' && Number.isInteger(rawTab)) {
      const byIdx = tabs[rawTab];
      return byIdx ? byIdx.id : null;
    }
    return null;
  }

  let lastExternalActiveTab: unknown = api.state?.activeTab;
  let activeTabId = resolveTabId(lastExternalActiveTab) || STUDIO_RIBBON_TABS[0].id;
  let lastExternalCollapsed: unknown = api.state?.ribbonCollapsed;
  let isCollapsed = Boolean(lastExternalCollapsed ?? false);
  let expandedOnClickAt = 0;

  const buttonIndex = new Map<string, RibbonButtonDef>();
  for (const tab of allTabs) {
    for (const grp of tab.groups) {
      for (const btn of grp.buttons) {
        buttonIndex.set(btn.id, btn);
      }
    }
  }
  const qabIndex = new Map<string, QabButtonDef>();
  for (const qb of QAB_BUTTONS) {
    qabIndex.set(qb.id, qb);
  }

  function renderButton(btn: RibbonButtonDef, s: NormalizedState): string {
    const disabled = isButtonDisabled(btn, s);
    const active = btn.activeWhen ? btn.activeWhen(s) : false;
    const pressedAttr = btn.activeWhen ? ` aria-pressed="${active ? 'true' : 'false'}"` : '';
    const isPausedResume = btn.id === 'test-play' && s.playState === 'paused';
    const effectiveBtn = isPausedResume
      ? {
          ...btn,
          command: 'simulationResumeActionV2',
          label: 'Resume',
          tooltip: 'Resume paused simulation (F5)',
          iconKey: 'simulationResumeActionV2',
        }
      : btn;
    const cls = btn.size === 'small' ? 'sr-btn-small' : 'sr-btn-large';
    return `<button type="button" class="${cls}${active ? ' is-active' : ''}" data-sr-btn="${escapeHtml(btn.id)}" data-sr-cmd="${escapeHtml(effectiveBtn.command)}" title="${escapeHtml(effectiveBtn.tooltip)}"${pressedAttr}${disabled ? ' disabled aria-disabled="true"' : ''}>${resolveIconHtml(effectiveBtn)}<span>${escapeHtml(effectiveBtn.label)}</span></button>`;
  }

  function renderGroup(grp: RibbonGroupDef, s: NormalizedState): string {
    const items: string[] = [];
    let i = 0;
    while (i < grp.buttons.length) {
      const b = grp.buttons[i];
      if (b.size === 'small') {
        const col: string[] = [];
        while (i < grp.buttons.length && grp.buttons[i].size === 'small' && col.length < 3) {
          col.push(renderButton(grp.buttons[i], s));
          i++;
        }
        items.push(`<div class="sr-small-col">${col.join('')}</div>`);
      } else {
        items.push(renderButton(b, s));
        i++;
      }
    }
    return `<div class="sr-group" role="group" aria-label="${escapeHtml(grp.label)}" data-sr-group="${escapeHtml(grp.id)}"><div class="sr-group-btns">${items.join('')}</div><div class="sr-group-label">${escapeHtml(grp.label)}</div></div>`;
  }

  let destroyed = false;
  let lastRenderedHtml = '';
  let lastRenderedTabId = '';
  let lastRootAttrsKey = '';

  function escapeAttrVal(val: string): string {
    return val.replace(/\\/g, '\\\\').replace(/"/g, '\\"');
  }

  function captureFocusSelector(): string | null {
    const active = doc.activeElement as HTMLElement | null;
    if (!active || !root.contains(active) || !active.dataset) return null;
    if (active.dataset.srTab) return `[data-sr-tab="${escapeAttrVal(active.dataset.srTab)}"]`;
    if (active.dataset.srBtn) return `[data-sr-btn="${escapeAttrVal(active.dataset.srBtn)}"]`;
    if (active.dataset.srQab) return `[data-sr-qab="${escapeAttrVal(active.dataset.srQab)}"]`;
    if (active.dataset.srCmd) return `[data-sr-cmd="${escapeAttrVal(active.dataset.srCmd)}"]`;
    return null;
  }

  function render(): void {
    if (destroyed) return;
    const focusSelector = captureFocusSelector();
    const s = normalizeState(api.state, doc);
    const visibleTabs = getVisibleTabs(s);
    const extTab = api.state?.activeTab;
    if (extTab !== lastExternalActiveTab) {
      lastExternalActiveTab = extTab;
      const resolved = resolveTabId(extTab, visibleTabs);
      if (resolved) activeTabId = resolved;
    }
    const extCollapsed = api.state?.ribbonCollapsed;
    if (extCollapsed !== lastExternalCollapsed) {
      lastExternalCollapsed = extCollapsed;
      isCollapsed = Boolean(extCollapsed);
    }

    const activeTab = visibleTabs.find((t) => t.id === activeTabId) || visibleTabs[0];
    activeTabId = activeTab.id;

    const rootAttrsKey = `${s.theme}|${s.ribbonNextGen ? 1 : 0}|${s.ribbonDensity}|${s.ribbonLabels}|${isCollapsed ? 1 : 0}|${activeTab.id}|${s.playState}`;
    if (rootAttrsKey !== lastRootAttrsKey) {
      lastRootAttrsKey = rootAttrsKey;
      root.dataset.theme = s.theme;
      root.classList.toggle('is-nextgen', s.ribbonNextGen);
      root.dataset.ribbonDensity = s.ribbonDensity;
      root.dataset.ribbonLabels = s.ribbonLabels;
      root.dataset.ribbonCollapsed = isCollapsed ? 'true' : 'false';
      root.dataset.activeTab = activeTab.id;
      root.dataset.playState = s.playState;
    }

    const qabHtml = QAB_BUTTONS.map((qb) => {
      const disabled = qb.disabledWhen ? qb.disabledWhen(s) : false;
      const active = qb.activeWhen ? qb.activeWhen(s) : false;
      const pressedAttr = qb.activeWhen ? ` aria-pressed="${active ? 'true' : 'false'}"` : '';
      const isDirtySave = qb.id === 'qab-save' && s.dirty;
      const isPausedPlay = qb.id === 'qab-play' && s.playState === 'paused';
      const cmd = isPausedPlay ? 'simulationResumeActionV2' : qb.command;
      const label = isDirtySave
        ? 'Save (Unsaved changes) (Ctrl+S)'
        : isPausedPlay
          ? 'Resume (F5)'
          : qb.label;
      const dirtyAttr = isDirtySave ? ' data-sr-dirty="true"' : '';
      const iconUrl = resolveQabIconUrl(isPausedPlay ? 'simulationResumeActionV2' : qb.iconKey);
      return `<button type="button" class="sr-qab-btn${active ? ' is-active' : ''}" data-sr-qab="${escapeHtml(qb.id)}" data-sr-cmd="${escapeHtml(cmd)}" title="${escapeHtml(label)}" aria-label="${escapeHtml(label)}"${pressedAttr}${dirtyAttr}${disabled ? ' disabled aria-disabled="true"' : ''}><img src="${escapeHtml(iconUrl)}" width="16" height="16" alt="" draggable="false" /></button>`;
    }).join('');

    const tabsHtml = visibleTabs.map((tab, idx) => {
      const selected = tab.id === activeTab.id;
      const ctxAttr = tab.contextual ? ` data-sr-contextual="${escapeHtml(tab.contextual)}"` : '';
      return `<button type="button" role="tab" id="sr-tab-${escapeHtml(tab.id)}" class="sr-tab" data-sr-tab="${escapeHtml(tab.id)}"${ctxAttr} aria-selected="${selected ? 'true' : 'false'}" aria-controls="sr-panel-${escapeHtml(tab.id)}" aria-posinset="${idx + 1}" aria-setsize="${visibleTabs.length}" tabindex="${selected ? '0' : '-1'}">${escapeHtml(tab.label)}</button>`;
    }).join('');

    const playCls =
      s.playState === 'paused'
        ? ' is-paused'
        : s.playState !== 'stopped'
          ? ' is-playing'
          : '';
    const selLabel = s.selectionCount === 1 ? '1 selected' : `${s.selectionCount} selected`;
    const camModeName = `${s.cameraMode.charAt(0).toUpperCase()}${s.cameraMode.slice(1)}`;
    const camLabel =
      s.projection === 'orthographic' ? `Cam: ${camModeName} (Ortho)` : `Cam: ${camModeName}`;
    const themeLabel = s.theme === 'dark' ? 'Dark' : 'Light';

    const bodyHtml = activeTab.groups.map((g) => renderGroup(g, s)).join('');

    const nextHtml = `<div class="sr-topbar" role="toolbar" aria-label="Studio Ribbon Header">
  <button type="button" class="sr-file-btn${s.fileMenuOpen ? ' is-active' : ''}" data-sr-cmd="FileMenuOpen" title="File Menu" aria-haspopup="menu" aria-expanded="${s.fileMenuOpen ? 'true' : 'false'}">FILE</button>
  <div class="sr-qab" role="toolbar" aria-label="Quick Access Bar">${qabHtml}</div>
  <div class="sr-tabs" role="tablist" aria-label="Ribbon Tabs">${tabsHtml}</div>
  <div class="sr-topbar-spacer"></div>
  <div class="sr-status-strip">
    <span class="sr-pill${playCls}" data-sr-state="play"><span class="sr-pill-dot" aria-hidden="true"></span>${escapeHtml(formatPlayStateLabel(s.playState))}</span>
    <span class="sr-pill" data-sr-state="selection">${escapeHtml(selLabel)}</span>
    <span class="sr-pill" data-sr-state="camera">${escapeHtml(camLabel)}</span>
    <button type="button" class="sr-theme-btn" data-sr-cmd="SettingsThemeToggle" title="Toggle Light/Dark theme" aria-label="Toggle Light/Dark theme" aria-pressed="${s.theme === 'dark' ? 'true' : 'false'}">${escapeHtml(themeLabel)}</button>
  </div>
</div>
<div class="sr-body" role="tabpanel" id="sr-panel-${escapeHtml(activeTab.id)}" aria-labelledby="sr-tab-${escapeHtml(activeTab.id)}" data-sr-panel="${escapeHtml(activeTab.id)}" aria-label="${escapeHtml(activeTab.label)} ribbon"${isCollapsed ? ' hidden aria-hidden="true"' : ''}>${bodyHtml}</div>`;

    if (nextHtml === lastRenderedHtml) {
      return;
    }

    const prevBody = root.querySelector<HTMLElement>('.sr-body');
    const prevScrollLeft =
      prevBody && lastRenderedTabId === activeTab.id ? prevBody.scrollLeft : 0;

    lastRenderedHtml = nextHtml;
    lastRenderedTabId = activeTab.id;
    root.innerHTML = nextHtml;

    if (prevScrollLeft > 0) {
      const nextBody = root.querySelector<HTMLElement>('.sr-body');
      if (nextBody) nextBody.scrollLeft = prevScrollLeft;
    }

    if (focusSelector) {
      const nextFocus = root.querySelector<HTMLButtonElement>(focusSelector);
      if (nextFocus && !nextFocus.disabled) {
        nextFocus.focus();
      }
    }
  }

  function targetElement(ev: Event): HTMLElement | null {
    const raw = ev.target as { nodeType?: number; parentElement?: HTMLElement | null } | null;
    if (!raw) return null;
    if (raw.nodeType === 1) return raw as unknown as HTMLElement;
    if (raw.nodeType === 3 && raw.parentElement) return raw.parentElement;
    return null;
  }

  function onClick(ev: MouseEvent): void {
    if (destroyed) return;
    const target = targetElement(ev);
    if (!target) return;

    const tabBtn = target.closest<HTMLButtonElement>('[data-sr-tab]');
    if (tabBtn) {
      const nextTab = tabBtn.dataset.srTab;
      if (nextTab && (nextTab !== activeTabId || isCollapsed)) {
        const tabChanged = nextTab !== activeTabId;
        if (isCollapsed) {
          expandedOnClickAt = Date.now();
        }
        activeTabId = nextTab;
        isCollapsed = false;
        render();
        if (tabChanged) {
          api.runCommand('RibbonSelectTab', { tab: nextTab });
        }
      }
      return;
    }

    const ribBtn = target.closest<HTMLButtonElement>('[data-sr-btn]');
    if (ribBtn) {
      if (ribBtn.disabled) return;
      const def = buttonIndex.get(ribBtn.dataset.srBtn || '');
      if (def) {
        const cmd = ribBtn.dataset.srCmd || def.command;
        api.runCommand(cmd, def.args);
      }
      return;
    }

    const qabBtn = target.closest<HTMLButtonElement>('[data-sr-qab]');
    if (qabBtn) {
      if (qabBtn.disabled) return;
      const def = qabIndex.get(qabBtn.dataset.srQab || '');
      if (def) {
        const cmd = qabBtn.dataset.srCmd || def.command;
        api.runCommand(cmd);
      }
      return;
    }

    const cmdBtn = target.closest<HTMLButtonElement>('[data-sr-cmd]');
    if (cmdBtn && !cmdBtn.disabled) {
      const cmd = cmdBtn.dataset.srCmd;
      if (cmd) {
        api.runCommand(cmd);
      }
    }
  }

  function onKeyDown(ev: KeyboardEvent): void {
    if (
      destroyed ||
      !ev.key ||
      ev.isComposing ||
      ev.keyCode === 229 ||
      ev.key === 'Process' ||
      ev.key === 'Dead'
    ) {
      return;
    }

    if (
      (ev.ctrlKey || ev.metaKey) &&
      !ev.altKey &&
      !ev.shiftKey &&
      ev.key === 'F1' &&
      !ev.defaultPrevented
    ) {
      ev.preventDefault();
      isCollapsed = !isCollapsed;
      render();
      return;
    }

    if (ev.altKey || ev.ctrlKey || ev.metaKey) {
      return;
    }
    const target = targetElement(ev);
    if (!target) return;

    if (target.matches('[data-sr-qab]')) {
      const enabledQab = Array.from(
        root.querySelectorAll<HTMLButtonElement>('[data-sr-qab]:not(:disabled)')
      );
      if (enabledQab.length === 0) return;
      const curIdx = enabledQab.indexOf(target as HTMLButtonElement);
      let nextIdx = -1;
      if (ev.key === 'ArrowRight') nextIdx = (curIdx + 1) % enabledQab.length;
      else if (ev.key === 'ArrowLeft') nextIdx = (curIdx - 1 + enabledQab.length) % enabledQab.length;
      else if (ev.key === 'Home') nextIdx = 0;
      else if (ev.key === 'End') nextIdx = enabledQab.length - 1;
      if (nextIdx >= 0) {
        ev.preventDefault();
        enabledQab[nextIdx]?.focus();
      }
      return;
    }

    if (target.matches('[data-sr-btn]')) {
      if (ev.key === 'ArrowUp' || ev.key === 'ArrowDown') {
        const col = target.closest('.sr-small-col');
        if (col) {
          const colBtns = Array.from(
            col.querySelectorAll<HTMLButtonElement>('[data-sr-btn]:not(:disabled)')
          );
          if (colBtns.length > 1) {
            const idx = colBtns.indexOf(target as HTMLButtonElement);
            const delta = ev.key === 'ArrowDown' ? 1 : -1;
            const nextBtn = colBtns[(idx + delta + colBtns.length) % colBtns.length];
            ev.preventDefault();
            nextBtn?.focus();
            return;
          }
        }
      }
      const enabledBtns = Array.from(
        root.querySelectorAll<HTMLButtonElement>('[data-sr-btn]:not(:disabled)')
      );
      if (enabledBtns.length === 0) return;
      const curIdx = enabledBtns.indexOf(target as HTMLButtonElement);
      let nextIdx = -1;
      if (ev.key === 'ArrowRight') nextIdx = (curIdx + 1) % enabledBtns.length;
      else if (ev.key === 'ArrowLeft') nextIdx = (curIdx - 1 + enabledBtns.length) % enabledBtns.length;
      else if (ev.key === 'Home') nextIdx = 0;
      else if (ev.key === 'End') nextIdx = enabledBtns.length - 1;
      if (nextIdx >= 0) {
        ev.preventDefault();
        const btnEl = enabledBtns[nextIdx];
        btnEl?.focus();
        btnEl?.scrollIntoView?.({ block: 'nearest', inline: 'nearest' });
      }
      return;
    }

    if (!target.matches('[data-sr-tab]')) return;
    if (ev.key === 'ArrowDown' && isCollapsed) {
      ev.preventDefault();
      isCollapsed = false;
      render();
      return;
    }
    const visibleTabs = getVisibleTabs(normalizeState(api.state, doc));
    if (visibleTabs.length === 0) return;
    let nextIdx = -1;
    if (ev.key === 'ArrowLeft' || ev.key === 'ArrowRight') {
      const curIdx = Math.max(
        0,
        visibleTabs.findIndex((t) => t.id === activeTabId)
      );
      const delta = ev.key === 'ArrowRight' ? 1 : -1;
      nextIdx = (curIdx + delta + visibleTabs.length) % visibleTabs.length;
    } else if (ev.key === 'Home') {
      nextIdx = 0;
    } else if (ev.key === 'End') {
      nextIdx = visibleTabs.length - 1;
    } else {
      return;
    }
    ev.preventDefault();
    const nextTabId = visibleTabs[nextIdx].id;
    if (nextTabId === activeTabId) return;
    activeTabId = nextTabId;
    render();
    const focusEl = root.querySelector<HTMLButtonElement>(
      `[data-sr-tab="${escapeAttrVal(activeTabId)}"]`
    );
    focusEl?.focus();
    focusEl?.scrollIntoView?.({ block: 'nearest', inline: 'nearest' });
    api.runCommand('RibbonSelectTab', { tab: activeTabId });
  }

  function onDblClick(ev: MouseEvent): void {
    if (destroyed) return;
    const target = targetElement(ev);
    if (!target || !target.closest('[data-sr-tab]')) return;
    if (Date.now() - expandedOnClickAt < 400) {
      expandedOnClickAt = 0;
      return;
    }
    isCollapsed = !isCollapsed;
    render();
  }

  function onFullScreenChange(): void {
    if (destroyed) return;
    render();
  }

  root.addEventListener('click', onClick);
  root.addEventListener('dblclick', onDblClick);
  root.addEventListener('keydown', onKeyDown);
  doc.addEventListener('fullscreenchange', onFullScreenChange);
  render();

  return {
    refresh(): void {
      if (destroyed) return;
      render();
    },
    getActiveTab(): string {
      return activeTabId;
    },
    setActiveTab(tab: string | number): void {
      if (destroyed) return;
      const visibleTabs = getVisibleTabs(normalizeState(api.state, doc));
      const resolved = resolveTabId(tab, visibleTabs);
      if (resolved && (resolved !== activeTabId || isCollapsed)) {
        const changed = resolved !== activeTabId;
        activeTabId = resolved;
        isCollapsed = false;
        render();
        if (changed) {
          api.runCommand('RibbonSelectTab', { tab: resolved });
        }
      }
    },
    isCollapsed(): boolean {
      return isCollapsed;
    },
    setCollapsed(collapsed: boolean): void {
      if (destroyed) return;
      const next = Boolean(collapsed);
      if (next !== isCollapsed) {
        isCollapsed = next;
        render();
      }
    },
    destroy(): void {
      if (destroyed) return;
      destroyed = true;
      lastRenderedHtml = '';
      lastRootAttrsKey = '';
      root.removeEventListener('click', onClick);
      root.removeEventListener('dblclick', onDblClick);
      root.removeEventListener('keydown', onKeyDown);
      doc.removeEventListener('fullscreenchange', onFullScreenChange);
      root.remove();
    },
  };
}
