/**
 * Shared TriggerFormModal component: defaults/prefill, validation failure,
 * successful submit (create/update messages), failed submit (Modal.error and
 * fallback message), action list add/remove, cancel close, custom title, plus
 * the pure-function branches of triggerToFormValues / formValuesToConfig.
 */
import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import React from 'react';
import TriggerFormModal, {
  formValuesToConfig,
  triggerToFormValues,
} from '@/components/TriggerFormModal';
import type { AgentTrigger } from '@/services/wingman';

// Modal footer buttons (locale-independent): the first primary button is OK, the default button is Cancel
const okButton = () =>
  document.body.querySelector('.ant-modal-footer .ant-btn-primary') as HTMLButtonElement;
const cancelButton = () =>
  document.body.querySelector('.ant-modal-footer .ant-btn-default') as HTMLButtonElement;

const sampleTrigger = {
  id: '9',
  name: 'hp-watch',
  enabled: false,
  type: 'ColorFound',
  condition: {
    type: 'ImageFound',
    value: 'boss.png',
    region: { x: 1, y: 2, width: 3, height: 4 },
    tolerance: 20,
    interval: 500,
    enabled: true,
  },
  actions: [{ type: 'Click', value: '', x: 10, y: 20, delay: 0 }],
  oneShot: true,
  cooldown: 3000,
  lastTriggered: false,
} as AgentTrigger;

function renderModal(props: Partial<Parameters<typeof TriggerFormModal>[0]> = {}) {
  const onSubmit = props.onSubmit ?? jest.fn().mockResolvedValue(undefined);
  const onClose = props.onClose ?? jest.fn();
  const onSaved = props.onSaved ?? jest.fn();
  render(
    <TriggerFormModal
      open
      onSubmit={onSubmit as any}
      onClose={onClose}
      onSaved={onSaved}
      {...props}
    />,
  );
  return { onSubmit, onClose, onSaved };
}

const fillName = (value: string) => {
  fireEvent.change(screen.getByPlaceholderText('如 hp-watch' /* i18n-keep: placeholder from src/components/TriggerFormModal */), { target: { value } });
};

describe('TriggerFormModal component', () => {
  it('does not render the modal when open=false', () => {
    render(<TriggerFormModal open={false} onSubmit={jest.fn()} onClose={jest.fn()} />);
    expect(document.querySelector('.ant-modal')).toBeNull();
  });

  it('new trigger: submits safe default config, onSaved reports created, and closes', async () => {
    const { onSubmit, onClose, onSaved } = renderModal({});
    expect(screen.getByText('新增触发器')).toBeInTheDocument(); // i18n-keep: title from src/components/TriggerFormModal

    fillName('t1');
    fireEvent.click(okButton());

    await waitFor(() => expect(onSubmit).toHaveBeenCalledTimes(1));
    expect(onSubmit.mock.calls[0][0]).toMatchObject({
      name: 't1',
      enabled: true,
      oneShot: false,
      cooldown: 0,
      condition: {
        type: 'ColorFound',
        value: '',
        tolerance: 10,
        interval: 1000,
        region: { x: 0, y: 0, width: 0, height: 0 },
      },
      actions: [],
    });
    await waitFor(() => expect(onSaved).toHaveBeenCalledWith('触发器 t1 已创建')); // i18n-keep: onSaved message from src/components/TriggerFormModal
    expect(onClose).toHaveBeenCalled();
  });

  it('edit prefill: title includes trigger name, payload matches triggerToFormValues, reports updated', async () => {
    const { onSubmit, onSaved, onClose } = renderModal({ initial: sampleTrigger });
    expect(screen.getByText('编辑触发器：hp-watch')).toBeInTheDocument(); // i18n-keep: title from src/components/TriggerFormModal

    fireEvent.click(okButton());

    await waitFor(() => expect(onSubmit).toHaveBeenCalledTimes(1));
    expect(onSubmit.mock.calls[0][0]).toEqual(
      formValuesToConfig(triggerToFormValues(sampleTrigger)),
    );
    await waitFor(() => expect(onSaved).toHaveBeenCalledWith('触发器 hp-watch 已更新')); // i18n-keep: onSaved message from src/components/TriggerFormModal
    expect(onClose).toHaveBeenCalled();
  });

  it('name is required: validation failure neither submits nor closes', async () => {
    const { onSubmit, onClose } = renderModal({});

    fireEvent.click(okButton());
    await waitFor(() => expect(screen.getByText('请输入触发器名称')).toBeInTheDocument()); // i18n-keep: validation message from src/components/TriggerFormModal

    expect(onSubmit).not.toHaveBeenCalled();
    expect(onClose).not.toHaveBeenCalled();
  });

  it('onSubmit rejection: shows an error without closing; falls back when message is missing', async () => {
    const onSubmit = jest
      .fn<Promise<unknown>, []>()
      .mockRejectedValueOnce(new Error('boom'))
      .mockRejectedValueOnce({});
    const { onClose } = renderModal({ onSubmit });

    fillName('t2');
    fireEvent.click(okButton());
    // antd renders the confirm title twice (.ant-modal-title and .ant-confirm-title), so use getAllByText
    await waitFor(() =>
      expect(screen.getAllByText('触发器保存失败').length).toBeGreaterThanOrEqual(1), // i18n-keep: Modal.error title from src/components/TriggerFormModal
    );
    expect(screen.getByText('boom')).toBeInTheDocument();
    expect(onClose).not.toHaveBeenCalled();

    // Second submit: a rejection with no message falls back to the default text
    fireEvent.click(okButton());
    await waitFor(() => expect(screen.getAllByText('保存失败').length).toBeGreaterThanOrEqual(1)); // i18n-keep: fallback message from src/components/TriggerFormModal
    expect(onClose).not.toHaveBeenCalled();
  });

  it('custom title overrides the default; Cancel calls onClose', () => {
    const { onClose } = renderModal({ title: '批量下发触发器' }); // i18n-keep: zh-CN locale value from src/locales/zh-CN/pages.ts
    expect(screen.getByText('批量下发触发器')).toBeInTheDocument(); // i18n-keep: zh-CN locale value from src/locales/zh-CN/pages.ts

    fireEvent.click(cancelButton());
    expect(onClose).toHaveBeenCalled();
  });

  it('action list: adding an action shows an input row, submit carries it, and removing hides it', async () => {
    const { onSubmit } = renderModal({});

    fireEvent.click(screen.getByText('添加动作')); // i18n-keep: button label from src/components/TriggerFormModal
    const actionValue = screen.getByPlaceholderText('脚本路径 / 按键 / 文本 / 消息' /* i18n-keep: placeholder from src/components/TriggerFormModal */);
    fireEvent.change(actionValue, { target: { value: 'heal.lua' } });

    fillName('t3');
    fireEvent.click(okButton());
    await waitFor(() => expect(onSubmit).toHaveBeenCalledTimes(1));
    expect(onSubmit.mock.calls[0][0].actions).toEqual([
      { type: 'Log', value: 'heal.lua', x: undefined, y: undefined, delay: undefined },
    ]);

    // Remove the action row
    const removeBtn = document.body.querySelector(
      '.ant-modal button.ant-btn-dangerous',
    ) as HTMLButtonElement;
    fireEvent.click(removeBtn);
    await waitFor(() =>
      expect(
        screen.queryByPlaceholderText('脚本路径 / 按键 / 文本 / 消息' /* i18n-keep: placeholder from src/components/TriggerFormModal */),
      ).not.toBeInTheDocument(),
    );
  });
});

describe('triggerToFormValues / formValuesToConfig', () => {
  it('prefills every field of a complete trigger', () => {
    expect(triggerToFormValues(sampleTrigger)).toEqual({
      name: 'hp-watch',
      enabled: false,
      oneShot: true,
      cooldown: 3000,
      condition: {
        type: 'ImageFound',
        value: 'boss.png',
        tolerance: 20,
        interval: 500,
        region: { x: 1, y: 2, width: 3, height: 4 },
      },
      actions: [{ type: 'Click', value: '', x: 10, y: 20, delay: 0 }],
    });
  });

  it('safely falls back to defaults for an empty trigger', () => {
    expect(triggerToFormValues({} as AgentTrigger)).toEqual({
      name: '',
      enabled: true,
      oneShot: false,
      cooldown: 0,
      condition: {
        type: 'ColorFound',
        value: '',
        tolerance: 10,
        interval: 1000,
        region: { x: 0, y: 0, width: 0, height: 0 },
      },
      actions: [],
    });
  });

  it('falls back to trigger.type when condition is missing and to Log for empty action fields', () => {
    const values = triggerToFormValues({
      name: 'hot',
      type: 'HotkeyPressed',
      actions: [{ value: 'F1' }],
    } as unknown as AgentTrigger);
    expect(values.condition.type).toBe('HotkeyPressed');
    expect(values.actions[0]).toEqual({ type: 'Log', value: 'F1', x: 0, y: 0, delay: 0 });
  });

  it('formValuesToConfig maps values into a TriggerConfig payload as-is', () => {
    const config = formValuesToConfig(triggerToFormValues(sampleTrigger));
    expect(config.name).toBe('hp-watch');
    expect(config.enabled).toBe(false);
    expect(config.oneShot).toBe(true);
    expect(config.cooldown).toBe(3000);
    expect(config.condition!.type).toBe('ImageFound');
    expect(config.condition!.region).toEqual({ x: 1, y: 2, width: 3, height: 4 });
    expect(config.actions![0]).toEqual({ type: 'Click', value: '', x: 10, y: 20, delay: 0 });
  });
});
