/**
 * antdApp.ts: App API instance registration and retrieval.
 */
import { getMessage, getNotification, setAppApi } from '@/utils/antdApp';

describe('antdApp', () => {
  it('returns undefined when not registered', () => {
    expect(getMessage()).toBeUndefined();
    expect(getNotification()).toBeUndefined();
  });

  it('message/notification are retrievable after setAppApi registration', () => {
    const message = { success: jest.fn() } as any;
    const notification = { open: jest.fn() } as any;
    setAppApi({ message, notification });

    expect(getMessage()).toBe(message);
    expect(getNotification()).toBe(notification);
  });
});
