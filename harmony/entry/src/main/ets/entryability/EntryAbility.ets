import { AbilityConstant, UIAbility, Want } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { Core } from '../common/Core';
import { Models } from '../common/Media';

export default class EntryAbility extends UIAbility {
  onCreate(want: Want, launchParam: AbilityConstant.LaunchParam): void {
    AppStorage.setOrCreate('abilityContext', this.context);
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    Core.init(this.context).then(() => Models.loadIfPresent(this.context));
    // UI-1：打开即进入主界面工作台
    windowStage.loadContent('pages/Index');
  }
}
