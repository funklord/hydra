// Compile-time stand-in, as NotificationAssistantService.java says.
package android.service.notification;

public final class Adjustment {
	public static final String KEY_CONTEXTUAL_ACTIONS = "key_contextual_actions";
	public static final String KEY_IMPORTANCE = "key_importance";
	public Adjustment(String pkg, String key, android.os.Bundle signals, CharSequence explanation,
	                  android.os.UserHandle user) { throw new RuntimeException("stub"); }
}
