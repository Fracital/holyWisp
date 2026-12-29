/* Roblox Studio Ribbon Component
 * Self-contained ribbon with Home, Model, Test, View, Plugins, and Settings tabs.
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
  theme: 'light' | 'dark';
  activeTool: string;
  canUndo: boolean;
  canRedo: boolean;
  snapToGrid: boolean;
  docks: Record<string, boolean>;
  toggles: Record<string, boolean>;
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
  simRole?: 'start' | 'pause' | 'stop' | 'restart';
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
}

interface QabButtonDef {
  id: string;
  command: string;
  label: string;
  iconKey: string;
  disabledWhen?: (s: NormalizedState) => boolean;
  activeWhen?: (s: NormalizedState) => boolean;
}

const QAB_BUTTONS: QabButtonDef[] = [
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
    label: 'Play (F5)',
    iconKey: 'simulationPlayAction',
    disabledWhen: (s) => s.playState !== 'stopped',
    activeWhen: (s) => s.playState === 'playing',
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
            tooltip: 'Edit pivot point',
            size: 'small',
            iconKey: 'editPivotAction',
            activeWhen: (s) => s.activeTool === 'pivot',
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
            tooltip: 'Toggle grid snapping',
            size: 'small',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.snapToGrid,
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
            id: 'home-position',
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
            tooltip: 'Rotate selection 90 degrees',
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
            tooltip: 'Clear current selection',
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
            tooltip: 'Edit pivot point',
            size: 'large',
            iconKey: 'editPivotAction',
            activeWhen: (s) => s.activeTool === 'pivot',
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
            tooltip: 'Toggle Snap to Grid',
            size: 'large',
            iconKey: 'toggle3DGridAction',
            activeWhen: (s) => s.snapToGrid,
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
          },
          {
            id: 'model-lock',
            command: 'ObjectLock',
            label: 'Lock',
            tooltip: 'Toggle Locked property (Alt+L)',
            size: 'small',
            iconKey: 'lockAction',
            requiresSelection: true,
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
            tooltip: 'Union selected parts',
            size: 'small',
            iconKey: 'unionSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-negate',
            command: 'SolidModelNegate',
            label: 'Negate',
            tooltip: 'Negate selected parts',
            size: 'small',
            iconKey: 'negateSelectionAction',
            requiresSelection: true,
          },
          {
            id: 'model-separate',
            command: 'SolidModelSeparate',
            label: 'Separate',
            tooltip: 'Separate union operation',
            size: 'small',
            iconKey: 'separateSelectionAction',
            requiresSelection: true,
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
            tooltip: 'Play solo (F5)',
            size: 'large',
            iconKey: 'simulationPlayAction',
            simRole: 'start',
            activeWhen: (s) => s.playState === 'playing',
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
            command: 'ViewZoomIn',
            label: 'Zoom',
            tooltip: 'Zoom camera in',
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
          },
          {
            id: 'view-cam-framing',
            command: 'ViewCameraFrameAll',
            label: 'Framing',
            tooltip: 'Frame entire scene in viewport',
            size: 'small',
            iconKey: 'viewBoundingBoxesAction',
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
        ],
      },
      {
        id: 'view-advanced',
        label: 'Advanced',
        buttons: [
          {
            id: 'view-adv-lighting',
            command: 'ViewAdvancedLighting',
            label: 'Lighting',
            tooltip: 'Configure Lighting service',
            size: 'small',
            classSprite: 'Lighting',
          },
          {
            id: 'view-adv-materials',
            command: 'ViewAdvancedMaterials',
            label: 'Materials',
            tooltip: 'Configure MaterialService',
            size: 'small',
            classSprite: 'MaterialService',
          },
          {
            id: 'view-adv-terrain',
            command: 'ViewAdvancedTerrain',
            label: 'Terrain',
            tooltip: 'Open Terrain Editor',
            size: 'small',
            iconKey: 'toggleTerrainToolsDockAction',
          },
          {
            id: 'view-adv-fog',
            command: 'ViewAdvancedFog',
            label: 'Fog',
            tooltip: 'Configure Lighting fog',
            size: 'small',
            iconKey: 'Smoke',
          },
          {
            id: 'view-adv-bloom',
            command: 'ViewAdvancedBloom',
            label: 'Bloom',
            tooltip: 'Configure BloomEffect',
            size: 'small',
            classSprite: 'BloomEffect',
          },
          {
            id: 'view-adv-shadowmap',
            command: 'ViewAdvancedShadowMap',
            label: 'ShadowMap',
            tooltip: 'Configure ShadowMap lighting technology',
            size: 'small',
            iconKey: 'SpotLight',
          },
          {
            id: 'view-adv-atmosphere',
            command: 'ViewAdvancedAtmosphere',
            label: 'Atmosphere',
            tooltip: 'Configure Atmosphere',
            size: 'small',
            classSprite: 'Atmosphere',
          },
          {
            id: 'view-adv-colorcorr',
            command: 'ViewAdvancedColorCorrection',
            label: 'ColorCorrection',
            tooltip: 'Configure ColorCorrectionEffect',
            size: 'small',
            classSprite: 'ColorCorrectionEffect',
          },
          {
            id: 'view-adv-dof',
            command: 'ViewAdvancedDepthOfField',
            label: 'DepthOfField',
            tooltip: 'Configure DepthOfFieldEffect',
            size: 'small',
            classSprite: 'DepthOfFieldEffect',
          },
          {
            id: 'view-adv-sunrays',
            command: 'ViewAdvancedSunRays',
            label: 'SunRays',
            tooltip: 'Configure SunRaysEffect',
            size: 'small',
            classSprite: 'SunRaysEffect',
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
            tooltip: 'Toggle wireframe rendering',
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
            id: 'view-fullscreen',
            command: 'ViewFullScreen',
            label: 'Full Screen',
            tooltip: 'Toggle Full Screen (F11)',
            size: 'large',
            iconKey: 'actionFullScreen',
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

function escapeHtml(s: string): string {
  return String(s)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function normalizeState(raw: Record<string, unknown> | undefined): NormalizedState {
  const s = raw || {};

  let selectionCount = 0;
  if (typeof s.selectionCount === 'number' && Number.isFinite(s.selectionCount)) {
    selectionCount = Math.max(0, Math.floor(s.selectionCount));
  } else if (Array.isArray(s.selectedIds)) {
    selectionCount = s.selectedIds.length;
  } else if (Array.isArray(s.selection)) {
    selectionCount = s.selection.length;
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
  } else if (s.paused === true) {
    playState = 'paused';
  } else if (s.running === true || s.isPlaying === true) {
    playState = 'playing';
  }

  const cameraMode =
    typeof s.cameraMode === 'string' && s.cameraMode.trim()
      ? s.cameraMode.trim().toLowerCase()
      : 'orbit';

  let theme: 'light' | 'dark' = 'light';
  if (s.theme === 'dark' || s.theme === 'light') {
    theme = s.theme;
  } else if (typeof document !== 'undefined') {
    const dt = document.documentElement.dataset.studioTheme;
    if (dt === 'dark' || dt === 'light') theme = dt;
  }

  let activeTool = 'select';
  if (typeof s.tool === 'string' && s.tool.trim()) {
    activeTool = s.tool.trim().toLowerCase();
  } else if (typeof s.activeTool === 'string' && s.activeTool.trim()) {
    activeTool = s.activeTool.trim().toLowerCase();
  } else if (typeof s.gizmoTool === 'number') {
    const map: Record<number, string> = { 0: 'select', 1: 'move', 2: 'scale', 3: 'rotate', 4: 'pivot' };
    activeTool = map[s.gizmoTool] || 'select';
  }

  const docksRaw = (s.docks && typeof s.docks === 'object' ? s.docks : {}) as Record<string, unknown>;
  const docks: Record<string, boolean> = {
    explorer: Boolean(docksRaw.explorer ?? s.explorer ?? true),
    properties: Boolean(docksRaw.properties ?? s.properties ?? true),
    output: Boolean(docksRaw.output ?? s.output ?? true),
    commandBar: Boolean(docksRaw.commandBar ?? s.commandBar ?? false),
    toolbox: Boolean(docksRaw.toolbox ?? s.toolbox ?? false),
    scriptEditor: Boolean(docksRaw.scriptEditor ?? s.scriptEditor ?? false),
    assetEditor: Boolean(docksRaw.assetEditor ?? s.assetEditor ?? false),
  };

  const toggles: Record<string, boolean> = {
    gameView: Boolean(s.gameView ?? false),
    toolbar: Boolean(s.toolbar ?? true),
    topbar: Boolean(s.topbar ?? false),
    wireframe: Boolean(s.wireframe ?? false),
    showGrid: Boolean(s.showGrid ?? true),
    uiTest: Boolean(s.uiTest ?? false),
    muted: Boolean(s.muted ?? false),
    profiler: Boolean(s.profiler ?? false),
    performance: Boolean(s.performance ?? false),
    statistics: Boolean(s.statistics ?? false),
  };

  return {
    selectionCount,
    playState,
    cameraMode,
    theme,
    activeTool,
    canUndo: s.canUndo !== false,
    canRedo: s.canRedo !== false,
    snapToGrid: Boolean(s.snapToGrid ?? true),
    docks,
    toggles,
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
  if (btn.simRole === 'start') {
    return s.playState !== 'stopped';
  }
  if (btn.simRole === 'pause' || btn.simRole === 'stop' || btn.simRole === 'restart') {
    return s.playState === 'stopped';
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
  // Take over the host cleanly without leaving duplicate ribbon markup behind.
  host.innerHTML = '';

  const root = document.createElement('div');
  root.className = 'sr-root';
  root.setAttribute('data-studio-ribbon', 'true');
  host.appendChild(root);

  let activeTabId = STUDIO_RIBBON_TABS[0].id;
  if (typeof api.state?.activeTab === 'string') {
    const requested = api.state.activeTab.toLowerCase();
    if (STUDIO_RIBBON_TABS.some((t) => t.id === requested)) {
      activeTabId = requested;
    }
  } else if (typeof api.state?.activeTab === 'number') {
    const byIdx = STUDIO_RIBBON_TABS[api.state.activeTab];
    if (byIdx) activeTabId = byIdx.id;
  }

  const buttonIndex = new Map<string, RibbonButtonDef>();
  for (const tab of STUDIO_RIBBON_TABS) {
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
    const cls = btn.size === 'small' ? 'sr-btn-small' : 'sr-btn-large';
    return `<button type="button" class="${cls}${active ? ' is-active' : ''}" data-sr-btn="${escapeHtml(btn.id)}" data-sr-cmd="${escapeHtml(btn.command)}" title="${escapeHtml(btn.tooltip)}"${disabled ? ' disabled aria-disabled="true"' : ''}>${resolveIconHtml(btn)}<span>${escapeHtml(btn.label)}</span></button>`;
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
    return `<div class="sr-group" data-sr-group="${escapeHtml(grp.id)}"><div class="sr-group-btns">${items.join('')}</div><div class="sr-group-label">${escapeHtml(grp.label)}</div></div>`;
  }

  function render(): void {
    const s = normalizeState(api.state);
    root.dataset.theme = s.theme;

    const activeTab =
      STUDIO_RIBBON_TABS.find((t) => t.id === activeTabId) || STUDIO_RIBBON_TABS[0];

    const qabHtml = QAB_BUTTONS.map((qb) => {
      const disabled = qb.disabledWhen ? qb.disabledWhen(s) : false;
      const active = qb.activeWhen ? qb.activeWhen(s) : false;
      const iconUrl = resolveQabIconUrl(qb.iconKey);
      return `<button type="button" class="sr-qab-btn${active ? ' is-active' : ''}" data-sr-qab="${escapeHtml(qb.id)}" data-sr-cmd="${escapeHtml(qb.command)}" title="${escapeHtml(qb.label)}" aria-label="${escapeHtml(qb.label)}"${disabled ? ' disabled aria-disabled="true"' : ''}><img src="${escapeHtml(iconUrl)}" width="16" height="16" alt="" draggable="false" /></button>`;
    }).join('');

    const tabsHtml = STUDIO_RIBBON_TABS.map((tab) => {
      const selected = tab.id === activeTab.id;
      return `<button type="button" role="tab" class="sr-tab" data-sr-tab="${escapeHtml(tab.id)}" aria-selected="${selected ? 'true' : 'false'}" tabindex="${selected ? '0' : '-1'}">${escapeHtml(tab.label)}</button>`;
    }).join('');

    const playCls =
      s.playState === 'paused'
        ? ' is-paused'
        : s.playState !== 'stopped'
          ? ' is-playing'
          : '';
    const selLabel = s.selectionCount === 1 ? '1 selected' : `${s.selectionCount} selected`;
    const camLabel = `Cam: ${s.cameraMode.charAt(0).toUpperCase()}${s.cameraMode.slice(1)}`;
    const themeLabel = s.theme === 'dark' ? 'Dark' : 'Light';

    const bodyHtml = activeTab.groups.map((g) => renderGroup(g, s)).join('');

    root.innerHTML = `<div class="sr-topbar" role="toolbar" aria-label="Studio Ribbon Header">
  <button type="button" class="sr-file-btn" data-sr-cmd="FileMenuOpen" title="File Menu">FILE</button>
  <div class="sr-qab" aria-label="Quick Access Bar">${qabHtml}</div>
  <div class="sr-tabs" role="tablist" aria-label="Ribbon Tabs">${tabsHtml}</div>
  <div class="sr-topbar-spacer"></div>
  <div class="sr-status-strip">
    <span class="sr-pill${playCls}" data-sr-state="play"><span class="sr-pill-dot" aria-hidden="true"></span>${escapeHtml(formatPlayStateLabel(s.playState))}</span>
    <span class="sr-pill" data-sr-state="selection">${escapeHtml(selLabel)}</span>
    <span class="sr-pill" data-sr-state="camera">${escapeHtml(camLabel)}</span>
    <button type="button" class="sr-theme-btn" data-sr-cmd="SettingsThemeToggle" title="Toggle Light/Dark theme">${escapeHtml(themeLabel)}</button>
  </div>
</div>
<div class="sr-body" role="tabpanel" data-sr-panel="${escapeHtml(activeTab.id)}" aria-label="${escapeHtml(activeTab.label)} ribbon">${bodyHtml}</div>`;
  }

  function onClick(ev: MouseEvent): void {
    const target = ev.target as HTMLElement | null;
    if (!target) return;

    const tabBtn = target.closest<HTMLButtonElement>('[data-sr-tab]');
    if (tabBtn) {
      const nextTab = tabBtn.dataset.srTab;
      if (nextTab && nextTab !== activeTabId) {
        activeTabId = nextTab;
        render();
        api.runCommand('RibbonSelectTab', { tab: nextTab });
      }
      return;
    }

    const ribBtn = target.closest<HTMLButtonElement>('[data-sr-btn]');
    if (ribBtn) {
      if (ribBtn.disabled) return;
      const def = buttonIndex.get(ribBtn.dataset.srBtn || '');
      if (def) {
        api.runCommand(def.command, def.args);
      }
      return;
    }

    const qabBtn = target.closest<HTMLButtonElement>('[data-sr-qab]');
    if (qabBtn) {
      if (qabBtn.disabled) return;
      const def = qabIndex.get(qabBtn.dataset.srQab || '');
      if (def) {
        api.runCommand(def.command);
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
    const target = ev.target as HTMLElement | null;
    if (!target || !target.matches('[data-sr-tab]')) return;
    if (ev.key !== 'ArrowLeft' && ev.key !== 'ArrowRight') return;
    ev.preventDefault();
    const curIdx = STUDIO_RIBBON_TABS.findIndex((t) => t.id === activeTabId);
    const delta = ev.key === 'ArrowRight' ? 1 : -1;
    const nextIdx = (curIdx + delta + STUDIO_RIBBON_TABS.length) % STUDIO_RIBBON_TABS.length;
    activeTabId = STUDIO_RIBBON_TABS[nextIdx].id;
    render();
    const focusEl = root.querySelector<HTMLButtonElement>(`[data-sr-tab="${activeTabId}"]`);
    focusEl?.focus();
    api.runCommand('RibbonSelectTab', { tab: activeTabId });
  }

  root.addEventListener('click', onClick);
  root.addEventListener('keydown', onKeyDown);
  render();

  return {
    refresh(): void {
      render();
    },
    destroy(): void {
      root.removeEventListener('click', onClick);
      root.removeEventListener('keydown', onKeyDown);
      root.remove();
    },
  };
}
