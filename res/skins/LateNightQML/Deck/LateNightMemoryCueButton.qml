import "../LateNightTheme"

LateNightControlButton {
    activeBackgroundSuffix: "active"
    activeColor: LateNightTheme.keyControlsPressedColor
    activeIconSuffix: LateNightTheme.isPaleMoon ? "active" : ""
    activeOpacity: 1.0
    backgroundSource: LateNightTheme.lateNightSubRegionButton("square")
    inactiveColor: LateNightTheme.deckDimButtonInactiveColor
    inactiveOpacity: 1.0
    pressedActivatesFill: true
    pressedBackgroundSuffix: "active"
    pressedIconSuffix: LateNightTheme.isPaleMoon ? "active" : ""
}
