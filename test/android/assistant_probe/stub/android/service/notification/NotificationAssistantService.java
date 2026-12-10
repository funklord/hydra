// Compile-time stand-in for a @SystemApi class the public android.jar
// leaves out; never packaged, so the device's own class is the one run.
package android.service.notification;

public abstract class NotificationAssistantService extends NotificationListenerService {
	public abstract Adjustment onNotificationEnqueued(StatusBarNotification sbn);
	public abstract void onNotificationSnoozedUntilContext(StatusBarNotification sbn, String snoozeCriterionId);
	public final void adjustNotification(Adjustment adjustment) { throw new RuntimeException("stub"); }
}
