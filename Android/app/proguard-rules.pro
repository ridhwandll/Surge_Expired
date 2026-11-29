# Java classes only native code calls (JNI), R8 sees no reference to them
-keep class com.surgetechnologies.surgeplayer.SurgeHttp { *; }
-keep class com.surgetechnologies.surgeplayer.SurgeHttp$Result { *; }
