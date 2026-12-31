if(MIXXX_REQUIRE_BOTH_KEYLOCK_ENGINES AND NOT (BUNGEE AND SIGNALSMITH))
  message(
    FATAL_ERROR
    "The integration build requires both BUNGEE=ON and SIGNALSMITH=ON"
  )
endif()
