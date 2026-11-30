/**
 * Layout Engine type definitions
 *
 * These types are used by the Layout Engine rendering logic.
 *
 * @module types/layout
 */

/**
 * Base props interface for renderers
 */
export interface BaseRendererProps {
  /** Layout configuration */
  layout: any;

  /** List of available functions */
  functions?: string[];

  /** Extra context data */
  context?: Record<string, any>;
}

/**
 * Render context
 *
 * Context information passed during rendering.
 */
export interface RenderContext {
  /** Workspace object key */
  objectKey: string;

  /** Current user info */
  user?: UserInfo;

  /** Permission list */
  permissions?: string[];

  /** Extra context data */
  extra?: Record<string, any>;
}

/**
 * User info
 */
export interface UserInfo {
  /** User ID */
  id: string;

  /** Username */
  username: string;

  /** Display name */
  displayName?: string;

  /** Role list */
  roles?: string[];

  /** Permission list */
  permissions?: string[];
}

/**
 * Function invocation params
 */
export interface FunctionInvokeParams {
  /** Function ID */
  functionId: string;

  /** Function arguments */
  params: Record<string, any>;

  /** Invocation options */
  options?: FunctionInvokeOptions;
}

/**
 * Function invocation options
 */
export interface FunctionInvokeOptions {
  /** Whether to show the loading state */
  showLoading?: boolean;

  /** Whether to show the success message */
  showSuccess?: boolean;

  /** Success message text */
  successMessage?: string;

  /** Whether to show the error message */
  showError?: boolean;

  /** Timeout in milliseconds */
  timeout?: number;
}

/**
 * Function invocation result
 */
export interface FunctionInvokeResult<T = any> {
  /** Whether the call succeeded */
  success: boolean;

  /** Returned data */
  data?: T;

  /** Error message */
  error?: string;

  /** Error code */
  errorCode?: string;

  /** Extra info */
  meta?: Record<string, any>;
}

/**
 * Renderer registry
 *
 * Used to register and look up custom renderers.
 */
export interface RendererRegistry {
  /** Register a renderer */
  register(type: string, renderer: React.ComponentType<any>): void;

  /** Get a renderer */
  get(type: string): React.ComponentType<any> | undefined;

  /** Whether a renderer is registered */
  has(type: string): boolean;

  /** Unregister a renderer */
  unregister(type: string): void;
}

/**
 * Field renderer props
 */
export interface FieldRendererProps {
  /** Field configuration */
  field: any;

  /** Field value */
  value: any;

  /** Change callback */
  onChange?: (value: any) => void;

  /** Whether the field is disabled */
  disabled?: boolean;

  /** Whether the field is read-only */
  readonly?: boolean;
}

/**
 * Column renderer props
 */
export interface ColumnRendererProps {
  /** Column configuration */
  column: any;

  /** Cell value */
  value: any;

  /** Row data */
  record: any;

  /** Row index */
  index: number;
}

/**
 * Action renderer props
 */
export interface ActionRendererProps {
  /** Action configuration */
  action: any;

  /** Current data */
  record?: any;

  /** Click callback */
  onClick?: (action: any, record?: any) => void;

  /** Whether the action is disabled */
  disabled?: boolean;
}

/**
 * Form values
 */
export type FormValues = Record<string, any>;

/**
 * Form instance
 */
export interface FormInstance {
  /** Get one field value */
  getFieldValue(name: string): any;

  /** Get all field values */
  getFieldsValue(): FormValues;

  /** Set one field value */
  setFieldValue(name: string, value: any): void;

  /** Set multiple field values */
  setFieldsValue(values: FormValues): void;

  /** Reset the form */
  resetFields(): void;

  /** Validate the form */
  validateFields(): Promise<FormValues>;

  /** Submit the form */
  submit(): void;
}

/**
 * List data source
 */
export interface ListDataSource<T = any> {
  /** Data list */
  data: T[];

  /** Total count */
  total: number;

  /** Current page number */
  current: number;

  /** Page size */
  pageSize: number;

  /** Whether data is loading */
  loading: boolean;
}

/**
 * List actions
 */
export interface ListActions {
  /** Refresh the list */
  refresh(): void;

  /** Reload (reset to the first page) */
  reload(): void;

  /** Jump to the given page */
  goToPage(page: number): void;

  /** Change the page size */
  changePageSize(pageSize: number): void;

  /** Search */
  search(values: FormValues): void;

  /** Reset the search */
  resetSearch(): void;
}

/**
 * Detail data
 */
export interface DetailData {
  /** Data */
  data: Record<string, any>;

  /** Whether data is loading */
  loading: boolean;

  /** Error message */
  error?: string;
}

/**
 * Detail actions
 */
export interface DetailActions {
  /** Refresh the detail */
  refresh(): void;

  /** Reload */
  reload(): void;
}

/**
 * Modal configuration
 */
export interface ModalConfig {
  /** Title */
  title: string;

  /** Width */
  width?: number | string;

  /** Whether the modal is draggable */
  draggable?: boolean;

  /** Whether the modal is fullscreen */
  fullscreen?: boolean;

  /** OK button text */
  okText?: string;

  /** Cancel button text */
  cancelText?: string;

  /** Whether to show the cancel button */
  showCancel?: boolean;
}

/**
 * Drawer configuration
 */
export interface DrawerConfig {
  /** Title */
  title: string;

  /** Width */
  width?: number | string;

  /** Placement */
  placement?: 'left' | 'right' | 'top' | 'bottom';

  /** OK button text */
  okText?: string;

  /** Cancel button text */
  cancelText?: string;

  /** Whether to show the cancel button */
  showCancel?: boolean;
}

/**
 * Render options
 */
export interface RenderOptions {
  /** Status map (for status rendering) */
  statusMap?: Record<
    string,
    { text: string; status: 'success' | 'error' | 'warning' | 'default' | 'processing' }
  >;

  /** Date format (for date/datetime rendering) */
  dateFormat?: string;

  /** Currency symbol (for money rendering) */
  currencySymbol?: string;

  /** Currency precision (for money rendering) */
  currencyPrecision?: number;

  /** Tag color (for tag rendering) */
  tagColor?: string | ((value: any) => string);

  /** Link target (for link rendering) */
  linkTarget?: '_blank' | '_self' | '_parent' | '_top';

  /** Image preview (for image rendering) */
  imagePreview?: boolean;

  /** Custom render function */
  customRender?: (value: any, record?: any) => React.ReactNode;
}

/**
 * Validation result
 */
export interface ValidationResult {
  /** Whether validation passed */
  valid: boolean;

  /** List of error messages */
  errors?: Array<{
    field: string;
    message: string;
  }>;
}

/**
 * Loading state
 */
export interface LoadingState {
  /** Whether data is loading */
  loading: boolean;

  /** Loading tip text */
  tip?: string;

  /** Delay before showing the loading state in milliseconds */
  delay?: number;
}

/**
 * Error state
 */
export interface ErrorState {
  /** Whether there is an error */
  hasError: boolean;

  /** Error message */
  message?: string;

  /** Error code */
  code?: string;

  /** Error details */
  details?: any;
}

/**
 * Component state
 */
export interface ComponentState {
  /** Loading state */
  loading: LoadingState;

  /** Error state */
  error: ErrorState;

  /** Data */
  data?: any;

  /** Extra state */
  extra?: Record<string, any>;
}
